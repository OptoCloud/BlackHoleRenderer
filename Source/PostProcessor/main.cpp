// PostProcessor: standalone post-processing CLI.
//
// The other half of the post-process design: the effects
// live ONCE in the shared PostProcessCore, run by the CPU post-process backend
// (the CUDA backend was removed), and are consumed both by the in-app renderer and
// by this standalone tool. End state: BlackHoleRenderer + PostProcessor over one PostProcessCore.
//
// This replaces the retired CPU LensFlare/FilmGrain tools: load a linear EXR
// (the renderer's `raw` export), run the shared grade (tone map + bloom + lens
// flare + film grain, all flag-driven), and write a multi-layer EXR with the
// untouched linear `raw` plus the graded `post` layer.
//
// The CPU backend (works on any machine) is the default and the export reference.
// --gpu runs the live GPU chain (PostProcessGpu/HeadlessGpuPost, its own Vulkan
// device, no window) instead.

#include "Assets/ExrWriter.h"
#include "Assets/ImageLoader.h"
#include "Assets/ImageWriter.h"
#include "PostProcessBackend/CpuPostProcessBackend.h"
#include "PostProcessCore/PostEffects.h"
#include "PostProcessCore/PostFrameBuilders.h"
#include "PostProcessCore/PostSettingsJson.h"
#include "Utils/ThreadPool.h"
#include "PostProcessGpu/GpuPostChain.h"
#include "PostProcessGpu/HeadlessGpuPost.h"
#include "PostProcessor/CommandLine.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <fstream>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <span>
#include <string>
#include <system_error>
#include <variant>

using namespace bhr;
using namespace bhr::post;

namespace {

// The render's header (EXR comments) as JSON; null when absent or not JSON.
nlohmann::json ReadHeader(const std::string& path)
{
    std::string comments;
    if (!ReadExrComments(path, comments)) return nullptr;
    try { return nlohmann::json::parse(comments); }
    catch (const std::exception&) { return nullptr; }
}

// The render's camera header: basis vectors and vertical field of view.
bool ReadCameraHeader(const nlohmann::json& j, double basis[3][3], double& fovYDeg)
{
    try
    {
        const auto& c = j.at("camera");
        constexpr std::array<const char*, 3> keys = {"basisRight", "basisUp", "basisForward"};
        for (int k = 0; k < 3; ++k)
            for (int i = 0; i < 3; ++i)
                basis[k][i] = c.at(keys[k]).at(i).get<double>();
        fovYDeg = c.at("fovYDeg").get<double>();
        return true;
    }
    catch (const std::exception&) { return false; }
}

// Rolling shutter: rotation from this frame's camera axes to the previous frame's.
bool ApplyMotionPrev(const nlohmann::json& cur, const nlohmann::json& prevHdr, PostProcessSettings& s)
{
    double c[3][3], prev[3][3], fov = 0.0, fovPrev = 0.0;
    if (!ReadCameraHeader(cur, c, fov) || !ReadCameraHeader(prevHdr, prev, fovPrev) || !(fov > 0.0))
        return false;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            s.rsRot[i * 3 + j] = static_cast<float>(prev[i][0] * c[j][0] + prev[i][1] * c[j][1] + prev[i][2] * c[j][2]);
    s.rsTanHalfFov = static_cast<float>(std::tan(0.5 * fov * 3.14159265358979 / 180.0));
    s.rsEnable     = true;
    return true;
}

// Vignetting follows the render's own lens unless told otherwise.
void VignetteFovFromHeader(const nlohmann::json& j, bool fovGiven, PostProcessSettings& s)
{
    if (!(s.vignette > 0.0f) || fovGiven || !j.is_object()) return;
    if (j.contains("camera") && j["camera"].is_object() && j["camera"].contains("fovYDeg")
        && j["camera"]["fovYDeg"].is_number())
        s.vignetteFovYDeg = j["camera"]["fovYDeg"].get<float>();
}

// This frame's drivers from its own header (--stress-from-metadata) and the flags.
PostDriverSample FrameSample(const PostMetaStress& meta, const nlohmann::json& hdr, const std::string& inPath,
                             PostProcessSettings& s)
{
    PostDriverSample smp;
    if (meta.enable)
    {
        if (!meta.setFrame && hdr.is_object() && hdr.contains("job") && hdr["job"].is_object())
        {
            const auto& f = hdr["job"]["frame"];
            if (f.is_number() && f.get<double>() >= 0.0) s.frameIndex = static_cast<uint32_t>(f.get<double>());
        }
        PostTelemetry t;
        if (PostTelemetryFromHeader(hdr, t))
            smp = PostSampleFromTelemetry(t, s.driverMapping);
        else
            std::fprintf(stderr, "--stress-from-metadata: no \"telemetry\" in '%s' (stress left as given)\n",
                         inPath.c_str());
    }
    auto& v = smp.v;
    if (meta.setRadiation) v[static_cast<int>(PostDriverBase::Radiation)] = meta.radiation;
    if (meta.setTidal)     v[static_cast<int>(PostDriverBase::Tidal)]     = meta.tidal;
    if (meta.setThermal)   v[static_cast<int>(PostDriverBase::Thermal)]   = meta.thermal;
    if (meta.setAxis)      smp.axis = PostAxis::Unknown;   // keep the --tidal-axis setting
    return smp;
}

void PrintResolved(const PostProcessSettings& r, const PostFrameInput& in)
{
    const PostEventState& fr = in.events[static_cast<int>(PostEventKind::LensFracture)];
    std::printf("resolved frame %u (t %.4f s): --radiation %.9g --tidal-ca %.9g --thermal %.9g --link %.9g "
                "--radiation-dose %.9g --tidal-peak %.9g --crack-shear %.9g",
                in.drivers.frame, in.drivers.time, r.stressRadiation, r.stressTidalCA, r.stressThermal,
                r.stressLink, r.stressDose, fr.fired ? in.drivers[kDriverTidalPeak] : 0.0f, r.crackShear);
    if (r.crackCount > 0)
    {
        std::printf(" --fracture-axes ");
        for (int k = 0; k < r.crackCount; ++k)
        {
            const float a = r.fractureAxis[k];
            if (k) std::printf(",");
            if (!(a > kFractureAxisUnknown + 1.0f))     std::printf("-");
            else if (!(a < kFractureAxisRadial - 1.0f)) std::printf("radial");
            else                                        std::printf("%.9g", fr.axisDeg[k]);
        }
    }
    std::printf("  (cracks %d, grain %.6g, bloom %.6g)\n", r.crackCount, r.grainStrength, r.bloomIntensity);
}

// True when `a` and `b` name the same file (or would, once created). Guards the
// input render: post-processing must never overwrite a raw render.
bool SamePath(const std::string& a, const std::string& b)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    if (fs::exists(a, ec) && fs::exists(b, ec) && fs::equivalent(a, b, ec)) return true;
    fs::path ca = fs::weakly_canonical(fs::absolute(a, ec), ec);
    fs::path cb = fs::weakly_canonical(fs::absolute(b, ec), ec);
    std::string sa = ca.lexically_normal().generic_string();
    std::string sb = cb.lexically_normal().generic_string();
#ifdef _WIN32
    for (auto& ch : sa) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    for (auto& ch : sb) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
#endif
    return sa == sb;
}

// Reads a JSON file; returns the error, empty on success.
std::string ReadJsonFile(const std::string& path, nlohmann::json& j)
{
    std::ifstream f(path);
    if (!f) return "cannot open '" + path + "'";
    try { j = nlohmann::json::parse(f); }
    catch (const std::exception& e) { return "'" + path + "' is not JSON: " + e.what(); }
    return {};
}

bool LoadJsonFile(const std::string& path, nlohmann::json& j, const char* what)
{
    const std::string err = ReadJsonFile(path, j);
    if (!err.empty()) std::fprintf(stderr, "%s: %s\n", what, err.c_str());
    return err.empty();
}

// --effects FILE: a post settings object, or one under "post" / "livePost".
std::string LoadEffects(const std::string& path, PostProcessSettings& s)
{
    nlohmann::json j;
    if (std::string err = ReadJsonFile(path, j); !err.empty()) return err;
    if (!j.is_object()) return "'" + path + "' is not a JSON object";
    if (auto it = j.find("post"); it != j.end() && it->is_object()) PostSettingsFromJson(*it, s);
    else if (auto lp = j.find("livePost"); lp != j.end() && lp->is_object()) PostSettingsFromJson(*lp, s);
    else PostSettingsFromJson(j, s);
    return {};
}

// The settings one frame is graded with. `track` = the sequence's drivers (null: this frame
// alone, from its header and the flags).
PostProcessSettings ResolveFrame(const PostCommandLine& o, const PostProcessSettings& authored,
                                 const nlohmann::json& hdr, const std::string& inPath,
                                 const PostDriverTrack* track, PostFrameInput* inOut = nullptr)
{
    const PostMetaStress& meta = o.meta;
    PostProcessSettings s = authored;
    VignetteFovFromHeader(hdr, o.fovGiven, s);
    PostFrameInput in;
    if (track)
    {
        PostDriverTrack t = *track;
        if (!t.frames.empty() && (meta.setRadiation || meta.setTidal || meta.setThermal))
        {   // a flag overrides this frame's driver in the file
            PostDriverSample& f = t.frames[std::min<size_t>(s.frameIndex, t.frames.size() - 1)];
            if (meta.setRadiation) f.v[static_cast<int>(PostDriverBase::Radiation)] = meta.radiation;
            if (meta.setTidal)     f.v[static_cast<int>(PostDriverBase::Tidal)]     = meta.tidal;
            if (meta.setThermal)   f.v[static_cast<int>(PostDriverBase::Thermal)]   = meta.thermal;
        }
        in = PostFrameInSequence(t, s, s.frameIndex);
    }
    else
    {
        const PostDriverSample smp = FrameSample(meta, hdr, inPath, s);
        in = PostFrameAlone(smp, s, s.frameIndex, 0.0, meta.pin.data());
        if (meta.enable)
            std::printf("stress-from-metadata: radiation %.3f%s, tidal %.3f%s, thermal %.3f%s, axis %s (%.1f deg), frame %u\n",
                        in.drivers[kDriverRadiation], meta.setRadiation ? " (flag)" : "",
                        in.drivers[kDriverTidal], meta.setTidal ? " (flag)" : "",
                        in.drivers[kDriverThermal], meta.setThermal ? " (flag)" : "",
                        smp.axis == PostAxis::Screen ? "projected" : smp.axis == PostAxis::Radial ? "radial" : "not set",
                        smp.axis == PostAxis::Screen ? smp.axisRad * 180.0 / 3.14159265358979 : 0.0, s.frameIndex);
    }
    PostEventState& fr = in.events[static_cast<int>(PostEventKind::LensFracture)];
    for (int k = 0; k < meta.axesGiven; ++k)
        fr.axis[k] = meta.axes[k];
    PostProcessSettings r = ResolvePostFrame(s, in);
    if (inOut) *inOut = in;
    return r;
}

std::vector<Half4> PackRaw(const HdrImage& img)
{
    const size_t n = static_cast<size_t>(img.width) * img.height;
    std::vector<Half4> raw(n);
    for (size_t i = 0; i < n; ++i)
        raw[i] = geo::ToHalf4(Vec3(img.pixels[i * 4 + 0], img.pixels[i * 4 + 1], img.pixels[i * 4 + 2]),
                              img.pixels[i * 4 + 3]);
    return raw;
}

std::filesystem::path ShaderDir(const char* argv0)
{
    // Shaders/Post/*.spv next to the executable (bhr_copy_shaders), else the cwd.
    std::error_code ec;
    std::filesystem::path dir = std::filesystem::path(argv0).parent_path() / "Shaders";
    if (!std::filesystem::exists(dir / "Post", ec)) dir = "Shaders";
    return dir;
}

void PrintApprox(uint32_t approx)
{
    if (approx & GpuPostChain::kApproxAutoSources)
        std::printf("  note: auto flare sources are CPU-only (explicit --flare-light only)\n");
    if (approx & GpuPostChain::kApproxImageGhosts)
        std::printf("  note: image ghosts are CPU-only (drawn as point ghosts)\n");
    if (approx & GpuPostChain::kApproxCrackScatter)
        std::printf("  note: crack-face scatter is CPU-only (direct light only)\n");
    if (approx & GpuPostChain::kApproxLensGridLimit)
        std::printf("  note: image too large for the GPU lens FFT (pyramid bloom instead)\n");
}

bool WriteOutputs(const std::string& exrPath, const std::string& pngPath, uint32_t w, uint32_t h,
                  const std::vector<Half4>& raw, const std::vector<Half4>& graded, uint32_t frame)
{
    // Multi-layer EXR: base (unnamed) channels = the untouched linear `raw` (the canonical
    // data); `post` = the graded result. Both are RGBA16F, and a Half4 buffer is exactly
    // uint16_t[4] per pixel, so it feeds the writer raw.
    if (!exrPath.empty())
    {
        std::vector<ExrLayer> layers = {
            ExrLayer{"",     ExrLayer::Format::RGBA16F, raw.data()},
            ExrLayer{"post", ExrLayer::Format::RGBA16F, graded.data()},
        };
        if (!WriteMultiLayerExr(exrPath, w, h, layers, "PostProcessor grade"))
        {
            std::fprintf(stderr, "Failed to write '%s'\n", exrPath.c_str());
            return false;
        }
    }
    // Optional 8-bit PNG of the graded (display-referred) layer, dithered (seed: the frame; BHR_DITHER).
    if (!pngPath.empty() && !WriteHalf4Png(pngPath, static_cast<int>(w), static_cast<int>(h), graded.data(), PngDitherFromEnv(frame)))
    {
        std::fprintf(stderr, "Failed to write '%s'\n", pngPath.c_str());
        return false;
    }
    return true;
}

// --sequence IN OUT: every *.exr of IN in name order, history from the drivers.
int RunSequence(const PostCommandLine& o, const char* argv0)
{
    const std::string& inDir = o.inPath;
    const std::string& outDir = o.outPath;
    const PostProcessSettings& authored = o.settings;
    namespace fs = std::filesystem;
    std::error_code ec;
    if (SamePath(inDir, outDir))
    {
        std::fprintf(stderr, "Refusing: the output directory is the input directory '%s'\n", inDir.c_str());
        return 1;
    }
    std::vector<std::string> files;
    for (const auto& e : fs::directory_iterator(inDir, ec))
        if (e.is_regular_file() && e.path().extension() == ".exr")
            files.push_back(e.path().string());
    std::sort(files.begin(), files.end());
    if (files.empty())
    {
        std::fprintf(stderr, "--sequence: no .exr in '%s'\n", inDir.c_str());
        return 1;
    }
    fs::create_directories(outDir, ec);

    // Headers (telemetry, camera) of every frame.
    std::vector<nlohmann::json> hdrs(files.size());
    ParallelFor(files.size(), [&](size_t i) { hdrs[i] = ReadHeader(files[i]); });

    PostDriverTrack track;
    if (!o.driversPath.empty())
    {
        nlohmann::json j;
        std::string err;
        if (!LoadJsonFile(o.driversPath, j, "--drivers") || !PostDriverTrackFromJson(j, track, &err))
        {
            std::fprintf(stderr, "--drivers: %s\n", err.c_str());
            return 1;
        }
    }
    else
    {
        double fps = 0.0;
        for (const auto& h : hdrs)
            if (h.is_object() && h.contains("job") && h["job"].is_object() && h["job"].contains("fps")
                && h["job"]["fps"].is_number())
            { fps = h["job"]["fps"].get<double>(); break; }
        track.fps = fps > 0.0 ? fps : 24.0;
        for (const auto& h : hdrs)
        {
            PostTelemetry t;
            PostTelemetryFromHeader(h, t);
            track.frames.push_back(PostSampleFromTelemetry(t, authored.driverMapping));
        }
        if (!o.driverArtPath.empty())
        {
            nlohmann::json art;
            std::string err;
            if (!LoadJsonFile(o.driverArtPath, art, "--driver-art") || !MergePostDriverArt(track, art, &err))
            {
                std::fprintf(stderr, "--driver-art: %s\n", err.c_str());
                return 1;
            }
        }
    }
    if (!o.writeDrivers.empty())
    {
        std::ofstream f(o.writeDrivers);
        f << PostDriverTrackToJson(track).dump(1) << "\n";
        if (!f) { std::fprintf(stderr, "Failed to write '%s'\n", o.writeDrivers.c_str()); return 1; }
    }

    const int last = o.last < 0 ? static_cast<int>(files.size()) - 1 : std::min(o.last, static_cast<int>(files.size()) - 1);
    const int first = std::min(o.first, last);
    std::printf("Sequence: %zu frames in '%s', grading %d..%d at %.4g fps (%s drivers)%s\n", files.size(), inDir.c_str(),
                first, last, track.fps, o.driversPath.empty() ? "EXR telemetry" : "file", o.gpu ? " on the GPU" : "");

    std::unique_ptr<HeadlessGpuPost> gpu;
    if (o.gpu)
    {
        gpu = std::make_unique<HeadlessGpuPost>();
        std::string why;
        if (!gpu->Init(ShaderDir(argv0).string(), &why))
        {
            std::fprintf(stderr, "--gpu: no usable GPU (%s)\n", why.c_str());
            return 2;
        }
    }

    std::atomic<int> next{first}, done{0}, failed{0};
    std::atomic<uint32_t> approxAll{0};
    std::mutex printMx;
    auto worker = [&]() {
        CpuPostProcessBackend be;
        uint32_t bw = 0, bh = 0;
        for (int i = next++; i <= last && failed == 0; i = next++)
        {
            PostProcessSettings s = authored;
            s.frameIndex = static_cast<uint32_t>(i);
            PostFrameInput in;
            PostProcessSettings r = ResolveFrame(o, s, hdrs[i], files[i], &track, &in);
            if (!o.noMotion && i > 0) ApplyMotionPrev(hdrs[i], hdrs[i - 1], r);
            HdrImage img;
            try { img = ImageLoader::Load(files[i]); }
            catch (const std::exception& e)
            {
                std::fprintf(stderr, "Failed to load '%s': %s\n", files[i].c_str(), e.what());
                ++failed;
                break;
            }
            const uint32_t w = static_cast<uint32_t>(img.width), h = static_cast<uint32_t>(img.height);
            const std::vector<Half4> raw = PackRaw(img);
            std::vector<Half4> graded;
            if (gpu)
            {
                uint32_t approx = 0;
                graded = gpu->Run(r, static_cast<int>(w), static_cast<int>(h), raw, nullptr, &approx);
                approxAll |= approx;
            }
            else
            {
                if (w != bw || h != bh)
                {
                    if (!be.Init(w, h)) { std::fprintf(stderr, "Failed to init post-process backend\n"); ++failed; break; }
                    bw = w; bh = h;
                }
                std::memcpy(be.InputBuffer(), raw.data(), raw.size() * sizeof(Half4));
                be.ApplyWithCameraStress(r);
                graded.assign(be.OutputBuffer(), be.OutputBuffer() + raw.size());
            }
            const std::string stem = (fs::path(outDir) / fs::path(files[i]).stem()).string();
            const bool exr = o.format != SequenceFormat::Png, png = o.format != SequenceFormat::Exr;
            if (!WriteOutputs(exr ? stem + ".exr" : "", png ? stem + ".png" : "", w, h, raw, graded, r.frameIndex))
            { ++failed; break; }
            const int n = ++done;
            std::lock_guard<std::mutex> lk(printMx);
            if (o.printResolved) PrintResolved(r, in);
            if (n % 24 == 0 || i == last) std::printf("  %d / %d frames\n", n, last - first + 1);
        }
    };
    const int jobs = gpu ? 1 : o.jobs;
    std::vector<std::thread> pool;
    for (int k = 1; k < jobs; ++k) pool.emplace_back(worker);
    worker();
    for (auto& t : pool) t.join();
    if (gpu) PrintApprox(approxAll);
    if (failed) return 1;
    std::printf("Wrote %d frames to %s\n", done.load(), outDir.c_str());
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    // The options are in CommandLine.cpp; `PostProcessor --help` lists them.
    const char* const* args = argv;
    const auto parsed = ParsePostArgs(std::span(args, static_cast<size_t>(argc)), LoadEffects);
    if (const auto* quit = std::get_if<PostCommandLineExit>(&parsed))
    {
        std::fputs(quit->out.c_str(), stdout);
        if (!quit->err.empty()) std::fprintf(stderr, "%s\n", quit->err.c_str());
        return quit->code;
    }
    const PostCommandLine& o = std::get<PostCommandLine>(parsed);
    const std::string& inPath = o.inPath;
    const std::string& outPath = o.outPath;
    const PostProcessSettings& s = o.settings;
    if (o.sequence)
        return RunSequence(o, argv[0]);

    if (SamePath(inPath, outPath) || (!o.pngPath.empty() && SamePath(inPath, o.pngPath)))
    {
        std::fprintf(stderr, "Refusing to write over the input '%s': choose a different output path.\n",
                     inPath.c_str());
        return 1;
    }

    PostDriverTrack track;
    if (!o.driversPath.empty())
    {
        nlohmann::json j;
        std::string err;
        if (!LoadJsonFile(o.driversPath, j, "--drivers") || !PostDriverTrackFromJson(j, track, &err))
        {
            std::fprintf(stderr, "--drivers: %s\n", err.c_str());
            return 1;
        }
    }

    const nlohmann::json hdr = ReadHeader(inPath);
    if (o.meta.enable && hdr.is_null())
    {
        std::fprintf(stderr, "--stress-from-metadata: '%s' has no JSON header\n", inPath.c_str());
        return 1;
    }
    PostFrameInput in;
    PostProcessSettings r = ResolveFrame(o, s, hdr, inPath, o.driversPath.empty() ? nullptr : &track, &in);
    if (!o.motionPrev.empty() && !ApplyMotionPrev(hdr, ReadHeader(o.motionPrev), r))
        std::fprintf(stderr, "--motion-prev: no camera header in '%s' or '%s' (rolling shutter off)\n",
                     inPath.c_str(), o.motionPrev.c_str());
    if (o.printResolved) PrintResolved(r, in);

    HdrImage img;
    try
    {
        img = ImageLoader::Load(inPath);
    }
    catch (const std::exception& e)
    {
        std::fprintf(stderr, "Failed to load '%s': %s\n", inPath.c_str(), e.what());
        return 1;
    }
    if (img.width <= 0 || img.height <= 0)
    {
        std::fprintf(stderr, "Empty image '%s'\n", inPath.c_str());
        return 1;
    }

    const uint32_t w = static_cast<uint32_t>(img.width);
    const uint32_t h = static_cast<uint32_t>(img.height);
    const std::vector<Half4> raw = PackRaw(img);   // the `raw` layer, never modified

    std::vector<Half4> graded;
    if (o.gpu)
    {
        HeadlessGpuPost gpu;
        std::string why;
        if (!gpu.Init(ShaderDir(argv[0]).string(), &why))
        {
            std::fprintf(stderr, "--gpu: no usable GPU (%s)\n", why.c_str());
            return 2;
        }
        double ms = 0.0;
        uint32_t approx = 0;
        try
        {
            graded = gpu.Run(r, static_cast<int>(w), static_cast<int>(h), raw, &ms, &approx);
        }
        catch (const std::exception& e)
        {
            std::fprintf(stderr, "--gpu: %s\n", e.what());
            return 2;
        }
        std::printf("GPU grade on %s: %.2f ms\n", gpu.DeviceName().c_str(), ms);
        PrintApprox(approx);
    }
    else
    {
        CpuPostProcessBackend be;
        if (!be.Init(w, h))
        {
            std::fprintf(stderr, "Failed to init post-process backend\n");
            return 1;
        }
        std::memcpy(be.InputBuffer(), raw.data(), raw.size() * sizeof(Half4));
        // Full offline chain incl. camera stress (bit-identical to Apply() when all
        // stress strengths are 0). The input buffer is never modified by any stage.
        be.ApplyWithCameraStress(r);
        graded.assign(be.OutputBuffer(), be.OutputBuffer() + raw.size());
    }

    if (!WriteOutputs(outPath, o.pngPath, w, h, raw, graded, r.frameIndex))
        return 1;
    std::printf("Wrote %s (%ux%u): base=raw(linear), layer 'post'=graded\n",
                outPath.c_str(), w, h);
    return 0;
}
