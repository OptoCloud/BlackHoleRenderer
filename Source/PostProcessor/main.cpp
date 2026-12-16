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

#include <nlohmann/json.hpp>

#include <algorithm>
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
#include <string>
#include <system_error>

using namespace bhr;
using namespace bhr::post;

namespace {

void PrintUsage()
{
    std::printf(
        "PostProcessor - shared CPU post-process grade (tone map, bloom, lens flare, film grain)\n"
        "Usage: PostProcessor <input.exr> <output.exr> [options]\n"
        "       PostProcessor --sequence <in_dir> <out_dir> [options]   (every *.exr in in_dir, in name order)\n"
        "\n"
        "  Effects and drivers (the effect system; see PostProcessCore/PostEffects.h):\n"
        "    --effects FILE        the grade as JSON: a post settings object (PostSettingsToJson), or a\n"
        "                          file holding one under \"post\" (timeline, user settings) or \"livePost\".\n"
        "                          Every effect: enable, max, response to the drivers; events (lens\n"
        "                          fracture by time or by threshold). Flags below override it.\n"
        "    --drivers FILE        per-frame drivers ({\"fps\":24,\"frames\":[{\"radiation\":..,\"tidal\":..,\n"
        "                          \"thermal\":..,\"gload\":..,\"speed\":..,\"thrust\":..,\"axis\":rad|\"radial\"}]}\n"
        "                          or a bare array of frames). --frame N picks the\n"
        "                          frame; its history (peaks, dose, events) is replayed from frame 0, so a\n"
        "                          frame graded alone equals the same frame of a --sequence grade.\n"
        "    --driver-art FILE     --sequence without --drivers: values in this drivers file (per frame,\n"
        "                          its last frame repeating) override the ones from the EXR telemetry\n"
        "    --write-drivers FILE  --sequence: save the drivers used (fps, frames) and continue\n"
        "    --print-resolved      print this frame's resolved strengths as the equivalent direct strength\n"
        "                          flags (--radiation, --tidal-ca, --thermal, --link, ...)\n"
        "  Sequence (--sequence): drivers from --drivers, else from every frame's EXR telemetry\n"
        "  (+ --driver-art); rolling shutter from the previous frame's camera unless --no-motion.\n"
        "    --format F            png (default) | exr | both: what is written per frame (name.png/.exr)\n"
        "    --first N --last N    frame range (default all)\n"
        "    --jobs N              frames graded at once (CPU; default 1, each also uses the thread pool)\n"
        "    --no-motion           no rolling-shutter skew\n"
        "\n"
        "  Tone map / exposure:\n"
        "    --exposure EV         exposure stops (default 0)\n"
        "    --tonemap OP          none | reinhard | aces | agx (default aces)\n"
        "    --png PATH            also write an 8-bit PNG of the graded layer\n"
        "    --gamma G             output gamma encode, <=0 to disable (default 2.2)\n"
        "    --gpu                 grade on the GPU (the live chain; Vulkan 1.3, BHR_GPU=<name> picks\n"
        "                          the device). The CPU grade (default) is the export reference: the\n"
        "                          GPU matches it to about one half-float step, except auto flare\n"
        "                          sources, image ghosts and crack-face scatter, which it leaves out\n"
        "                          (printed when used)\n"
        "  Bloom:\n"
        "    --no-bloom            disable bloom (on by default)\n"
        "    --bloom-intensity V   (default 0.05)\n"
        "    --bloom-model M       lens (default): image convolved with the lens PSF, a glare\n"
        "                          halo plus the diffraction spikes; pyramid: bright-pass mips\n"
        "    --bloom-halo V        lens: glare halo core radius, frame heights (default 0.004)\n"
        "    --bloom-threshold V   pyramid: (default 1.0)\n"
        "    --bloom-knee V        pyramid: soft-knee half-width (default 0.5)\n"
        "    --bloom-scatter V     pyramid: upsample energy scatter (default 0.85)\n"
        "  Lens flare (physically-based: diffraction starburst + lens ghosts):\n"
        "    --flare               enable (off by default)\n"
        "    --flare-intensity V   master mix (default 0.15)\n"
        "    --aperture-blades N   iris blade count, 0=round (default 7)\n"
        "    --aperture-rotation V iris rotation, radians (default 0)\n"
        "    --aperture-roundness V 0=polygon..1=circle (default 0.10)\n"
        "    --aperture-curvature V blade bulge 0..1 (default 0.20)\n"
        "    --no-diffraction      disable the starburst\n"
        "    --diffraction-scale V streak size (default 0.55)\n"
        "    --diffraction-strength V (default 1.0)\n"
        "    --diffraction-softness V  aberration blur of the spikes, grows with radius\n"
        "                          (default 0.035, 0 = ideal lens)\n"
        "    --lens-dust V         enable dust on the front element, amount (1 = ~2000 grains)\n"
        "    --lens-smudge V       enable fingerprint smudges on the front element, strength\n"
        "    --lens-dirt-seed N    which dust / smudge pattern (default 7)\n"
        "    --no-ghosts           disable lens ghosts\n"
        "    --ghost-strength V    (default 0.6)\n"
        "    --ghost-source S      image (default): every ghost of the whole image, flipped and\n"
        "                          scaled through the centre and iris-blurred; points: ghosts\n"
        "                          of the point lights only\n"
        "    --ghost-dispersion V  coating tint spread (default 0.30)\n"
        "    --flare-light U V R G B  add an explicit point light (repeatable). Ghosts and\n"
        "                          the starburst come ONLY from these point emitters.\n"
        "    --flare-auto-sources  also auto-detect UNRESOLVED point sources in the HDR\n"
        "                          (off by default; extended/elongated light is rejected)\n"
        "    --flare-threshold V   auto-source luminance cutoff (default 2.0)\n"
        "    --flare-sources N     max auto sources (default 8)\n"
        "    --anamorphic-streak V horizontal blue streak strength, 0 = off (default 0)\n"
        "    --streak-length V     streak half-width in frame heights (default 0.6)\n"
        "  Film grain:\n"
        "    --grain               enable (off by default)\n"
        "    --grain-strength V    (default 0.06)\n"
        "    --grain-clump V       cluster size, >1 coarser (default 1.8)\n"
        "    --grain-chroma V      chroma noise fraction (default 0.12)\n"
        "    --grain-seed N        (default 42)\n"
        "  Camera realism (all off by default):\n"
        "    --lateral-ca PX       lens lateral colour: R-B split at the frame corner, px per 1080 rows\n"
        "    --vignette V          natural cos^4 falloff, 0..1 mix of the full law\n"
        "    --vignette-fov DEG    vertical field of view for it (default: the render's own\n"
        "                          camera.fovYDeg from the EXR header, else 60)\n"
        "    --sensor-noise GAIN   digital sensor shot + read noise at this ISO gain over base\n"
        "                          (1 = clean base ISO, 8 = ISO ~800, 32 = very noisy)\n"
        "    --read-noise E        read noise, electrons rms (default 3)\n"
        "  Camera stress & failure (each strength 0..1+, 0 = off; ~0.3-0.5 tasteful, 1 severe).\n"
        "  --radiation, --tidal-ca and --thermal set this frame's DRIVERS (the default responses pass\n"
        "  them straight through: max 1 x driver); --radiation-dose and --tidal-peak pin the history:\n"
        "    --radiation S         particle hits: hot pixels, tracks, small blooms (HDR, pre-tonemap)\n"
        "    --tidal-ca S          tidal chromatic aberration, R out / B in (HDR, pre-tonemap)\n"
        "    --tidal-axis DEG      make --tidal-ca an anisotropic stretch along this screen\n"
        "                          axis (0 = +x, counter-clockwise; default radial)\n"
        "    --thermal S           hot sensor (physical style): raised grainy dark floor, hot and\n"
        "                          dead pixels, blinking pixels, row noise and a drifting supply\n"
        "                          band. Also drives --link unless that is given.\n"
        "    --link S              transport + codec failures (physical style): lost, repeated and\n"
        "                          zeroed lines, sheared and rolled frames, Bayer colour slips,\n"
        "                          lost H.264 slices that smear until the keyframe, JPEG desync\n"
        "    --glitch-style S      physical (default) | classic (the original banding, dropouts\n"
        "                          and garbage rectangles, all from --thermal) | camera (the\n"
        "                          classic look from causes inside the camera, never --link:\n"
        "                          tidal -> defocus, astigmatism along the tidal axis, lens\n"
        "                          cracks that split the image; thermal -> readout banding,\n"
        "                          dark current, noise, blooming + clipping; radiation -> row,\n"
        "                          bank and register upsets held until a watchdog reset;\n"
        "                          dose -> hot pixels, dead/stuck pixels, defect columns)\n"
        "                          With physical, --radiation also causes register upsets: a\n"
        "                          gain / black level / ADC bit step held for frames, then a\n"
        "                          black reset frame.\n"
        "    --radiation-dose D    camera style: radiation integrated so far, strength x seconds\n"
        "                          (permanent damage grows with it; default 8 x --radiation)\n"
        "    --tidal-peak P        camera style: highest tidal strength so far (cracks stay open;\n"
        "                          default the current --tidal-ca)\n"
        "    --fracture-axes A0,A1,A2,A3  camera style: screen tidal axis when each crack formed\n"
        "                          (history; keeps the cracks fixed), degrees like --tidal-axis;\n"
        "                          \"radial\" = tension along the view, \"-\" = unknown (current axis)\n"
        "    --crack-shear X       camera style: scale of the image shift between cracked\n"
        "                          fragments (default 2.5)\n"
        "    --crack-site lens|cover  camera style: which glass cracks: a lens element near the\n"
        "                          stop (default: no visible line, displaced copies of the frame\n"
        "                          and flare) or the flat cover glass over the sensor (soft lines)\n"
        "    --motion-prev EXR     camera style: the previous frame's render; its camera header\n"
        "                          gives the rotation for rolling-shutter skew\n"
        "    --readout F           camera style: readout time / frame time when cool (default 0.5;\n"
        "                          it triples at thermal 1)\n"
        "    --stress-seed N       per-frame randomness seed (default 0)\n"
        "    --frame N             frame index, also animates grain + stress (default 0)\n"
        "  VHS (the recording medium, last in the chain; every stage simulated as signals: FM luma,\n"
        "  colour-under chroma, heads, tape, servo, playback electronics):\n"
        "    --vhs W               enable, tape and head wear W (0 off, 0.05 nearly fresh .. 1 worn .. 2 wrecked)\n"
        "    --vhs-format F        ntsc (default) | pal\n"
        "    --vhs-speed S         sp (default) | lp | ep: narrower tracks, more noise and crosstalk\n"
        "    --vhs-generations N   1 = the original tape, 2 = a dub of it, ... (max 5)\n"
        "    --vhs-tracking T      tracking control: head off the track centre, x track pitch (default 0)\n"
        "    --vhs-tension X       record/play tape tension mismatch (skew), x default (default 1)\n"
        "    --vhs-jitter X        drum and motor time base error, x default (default 1)\n"
        "    --vhs-head-switch L   head switch, lines before vertical sync (default 6.5)\n"
        "    --vhs-sharpness S     playback detail enhancer (default 0.5)\n"
        "    --vhs-clog C          second video head clogged with oxide, 0..1 (default 0)\n"
        "    --vhs-noise X         tape and head noise, x default (default 1)\n"
        "    --vhs-display D       tv (default: the set's horizontal PLL) | tbc (line time base corrector)\n"
        "    --vhs-seed N          decks and tape (default 1); the frame index (--frame) picks the fields\n"
        "  Stress from the render's own telemetry (EXR header written by --render-still/-sequence):\n"
        "    --stress-from-metadata  set --radiation, --tidal-ca (+ --tidal-axis), --thermal and\n"
        "                          --frame from the input's \"telemetry\"/\"camera\"/\"job\" metadata.\n"
        "                          Explicit --radiation/--tidal-ca/--tidal-axis/--thermal/--frame win.\n"
        "                          Mapping (monotone, saturating at 1.5):\n"
        "                            radiation = clamp(log10(F/F0) / log10(F1/F0), 0, 1.5)  F = radiationFlux_Wm2\n"
        "                            tidal-ca  = clamp(log10(g/G0) / log10(G1/G0), 0, 1.5)  g = tidal_g\n"
        "                            thermal   = clamp((T - T0) / (T1 - T0), 0, 1.5)       T = temperatureK\n"
        "                          tidal-axis = the world tidalAxis projected on the camera's right/up\n"
        "                          plane (radial when it points within ~11 deg of the view axis).\n"
        "    --flux-range F0 F1    W/m2 (default 1361 1e7: solar constant at Earth .. ~7000 suns)\n"
        "    --tidal-range G0 G1   Earth g (default 0.01 10)\n"
        "    --temp-range T0 T1    K (default 330 500: electronics hot .. solder failing)\n"
        "    (also g-load = log map of properAccel_g over 1 .. 100 g, speed = speedLocal, thrust)\n"
        "\n"
        "  The input EXR is never modified; the output path must differ from it.\n");
}

std::string g_pngPath;   // optional 8-bit preview of the graded layer (--png)
bool        g_gpu = false; // --gpu: grade with the GPU post chain instead of the CPU reference
bool        g_fovGiven = false;   // --vignette-fov given (else read from the EXR header)
std::string g_motionPrev;         // --motion-prev: previous frame's EXR (rolling shutter)

// Effect system inputs.
std::string g_driversPath, g_driverArtPath, g_writeDrivers;
bool        g_printResolved = false;
// --sequence
bool        g_sequence = false;
std::string g_format = "png";
int         g_first = 0, g_last = -1, g_jobs = 1;
bool        g_noMotion = false;

// --stress-from-metadata and the per-frame flags (they set this frame's drivers).
struct MetaStress
{
    bool enable = false;
    // Which stress flags were given explicitly (they override the metadata).
    bool setRadiation = false, setTidal = false, setAxis = false, setThermal = false, setFrame = false;
    float radiation = 0.0f, tidal = 0.0f, thermal = 0.0f;
    float pin[kPostDriverCount];          // --radiation-dose / --tidal-peak (NaN = not given)
    int   axesGiven = 0;                  // --fracture-axes entries
    float axes[4] = {kFractureAxisUnknown, kFractureAxisUnknown, kFractureAxisUnknown, kFractureAxisUnknown};
    MetaStress() { for (float& p : pin) p = NAN; }
};
MetaStress g_meta;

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
        const char* keys[3] = {"basisRight", "basisUp", "basisForward"};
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
void VignetteFovFromHeader(const nlohmann::json& j, PostProcessSettings& s)
{
    if (!(s.vignette > 0.0f) || g_fovGiven || !j.is_object()) return;
    if (j.contains("camera") && j["camera"].is_object() && j["camera"].contains("fovYDeg")
        && j["camera"]["fovYDeg"].is_number())
        s.vignetteFovYDeg = j["camera"]["fovYDeg"].get<float>();
}

// This frame's drivers from its own header (--stress-from-metadata) and the flags.
PostDriverSample FrameSample(const nlohmann::json& hdr, const std::string& inPath, PostProcessSettings& s)
{
    PostDriverSample smp;
    if (g_meta.enable)
    {
        if (!g_meta.setFrame && hdr.is_object() && hdr.contains("job") && hdr["job"].is_object())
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
    if (g_meta.setRadiation) v[static_cast<int>(PostDriverBase::Radiation)] = g_meta.radiation;
    if (g_meta.setTidal)     v[static_cast<int>(PostDriverBase::Tidal)]     = g_meta.tidal;
    if (g_meta.setThermal)   v[static_cast<int>(PostDriverBase::Thermal)]   = g_meta.thermal;
    if (g_meta.setAxis)      smp.axis = PostAxis::Unknown;   // keep the --tidal-axis setting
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

bool LoadJsonFile(const std::string& path, nlohmann::json& j, const char* what)
{
    std::ifstream f(path);
    if (!f)
    {
        std::fprintf(stderr, "%s: cannot open '%s'\n", what, path.c_str());
        return false;
    }
    try { j = nlohmann::json::parse(f); }
    catch (const std::exception& e)
    {
        std::fprintf(stderr, "%s: '%s' is not JSON: %s\n", what, path.c_str(), e.what());
        return false;
    }
    return true;
}

// --effects FILE: a post settings object, or one under "post" / "livePost".
bool LoadEffects(const std::string& path, PostProcessSettings& s)
{
    nlohmann::json j;
    if (!LoadJsonFile(path, j, "--effects")) return false;
    if (!j.is_object())
    {
        std::fprintf(stderr, "--effects: '%s' is not a JSON object\n", path.c_str());
        return false;
    }
    if (auto it = j.find("post"); it != j.end() && it->is_object()) PostSettingsFromJson(*it, s);
    else if (auto lp = j.find("livePost"); lp != j.end() && lp->is_object()) PostSettingsFromJson(*lp, s);
    else PostSettingsFromJson(j, s);
    return true;
}

bool ParseArgs(int argc, char** argv, std::string& inPath, std::string& outPath,
               PostProcessSettings& s)
{
    int first = 3;
    if (argc >= 2 && std::string(argv[1]) == "--sequence")
    {
        g_sequence = true;
        first = 4;
        if (argc < 4) return false;
        inPath  = argv[2];
        outPath = argv[3];
    }
    else
    {
        if (argc < 3) return false;
        inPath  = argv[1];
        outPath = argv[2];
    }

    bool missing = false;       // a flag was given without its value
    for (int i = first; i < argc; ++i)
    {
        const std::string a = argv[i];
        // A flag at the end of the line without its value is an error, not a silent 0.
        auto nextS = [&]() -> std::string {
            if (i + 1 < argc) return argv[++i];
            std::fprintf(stderr, "Missing value after %s\n", a.c_str());
            missing = true;
            return "";
        };
        auto nextF = [&]() -> float { return static_cast<float>(std::atof(nextS().c_str())); };
        auto nextI = [&]() -> int   { return std::atoi(nextS().c_str()); };

        if      (a == "--effects")         (void)nextS();   // loaded first (main), flags override it
        else if (a == "--drivers")         g_driversPath = nextS();
        else if (a == "--driver-art")      g_driverArtPath = nextS();
        else if (a == "--write-drivers")   g_writeDrivers = nextS();
        else if (a == "--print-resolved")  g_printResolved = true;
        else if (a == "--format")
        {
            g_format = nextS();
            if (g_format != "png" && g_format != "exr" && g_format != "both")
            { std::fprintf(stderr, "--format: png, exr or both\n"); return false; }
        }
        else if (a == "--first")           g_first = std::max(0, nextI());
        else if (a == "--last")            g_last = nextI();
        else if (a == "--jobs")            g_jobs = std::clamp(nextI(), 1, 64);
        else if (a == "--no-motion")       g_noMotion = true;
        else if (a == "--exposure")        s.exposureEV = nextF();
        else if (a == "--png")             g_pngPath = nextS();
        else if (a == "--gpu")             g_gpu = true;
        else if (a == "--gamma")          s.gamma = nextF();
        else if (a == "--tonemap")
        {
            std::string op = nextS();
            if      (op == "none")     s.tonemap = TonemapOperator::None;
            else if (op == "reinhard") s.tonemap = TonemapOperator::Reinhard;
            else if (op == "aces")     s.tonemap = TonemapOperator::ACES;
            else if (op == "agx")      s.tonemap = TonemapOperator::AgX;
            else { std::fprintf(stderr, "Unknown tonemap operator: %s\n", op.c_str()); return false; }
        }
        else if (a == "--no-bloom")        s.bloomEnable = false;
        else if (a == "--bloom-intensity") s.bloomIntensity = nextF();
        else if (a == "--bloom-threshold") s.bloomThreshold = nextF();
        else if (a == "--bloom-knee")      s.bloomKnee = nextF();
        else if (a == "--bloom-scatter")   s.bloomScatter = nextF();
        else if (a == "--bloom-halo")      s.bloomHaloRadius = nextF();
        else if (a == "--bloom-model")
        {
            const std::string m = nextS();
            if      (m == "lens")    s.bloomMode = PostProcessSettings::BloomMode::Lens;
            else if (m == "pyramid") s.bloomMode = PostProcessSettings::BloomMode::Pyramid;
            else { std::fprintf(stderr, "Unknown bloom model: %s\n", m.c_str()); return false; }
        }
        else if (a == "--flare")                s.flareEnable = true;
        else if (a == "--flare-intensity")      s.flareIntensity = nextF();
        else if (a == "--aperture-blades")      s.apertureBlades = nextI();
        else if (a == "--aperture-rotation")    s.apertureRotation = nextF();
        else if (a == "--aperture-roundness")   s.apertureRoundness = nextF();
        else if (a == "--aperture-curvature")   s.apertureCurvature = nextF();
        else if (a == "--no-diffraction")       s.diffractionEnable = false;
        else if (a == "--diffraction-scale")    s.diffractionScale = nextF();
        else if (a == "--diffraction-strength") s.diffractionStrength = nextF();
        else if (a == "--diffraction-softness") s.diffractionSoftness = nextF();
        else if (a == "--lens-dust")            { s.lensDustEnable = true;   s.lensDust = nextF(); }
        else if (a == "--lens-smudge")          { s.lensSmudgeEnable = true; s.lensSmudge = nextF(); }
        else if (a == "--lens-dirt-seed")       s.lensDirtSeed = static_cast<uint32_t>(nextI());
        else if (a == "--no-ghosts")            s.ghostsEnable = false;
        else if (a == "--ghost-strength")       s.ghostStrength = nextF();
        else if (a == "--ghost-source")
        {
            const std::string m = nextS();
            if      (m == "image")  s.ghostSource = PostProcessSettings::GhostSource::Image;
            else if (m == "points") s.ghostSource = PostProcessSettings::GhostSource::Points;
            else { std::fprintf(stderr, "Unknown ghost source: %s\n", m.c_str()); return false; }
        }
        else if (a == "--ghost-dispersion")     s.ghostDispersion = nextF();
        else if (a == "--flare-threshold")      s.sourceThreshold = nextF();
        else if (a == "--anamorphic-streak")    { s.anamorphicStreak = nextF(); s.anamorphicEnable = true; }
        else if (a == "--streak-length")        s.streakLength = nextF();
        else if (a == "--flare-sources")        s.maxAutoSources = nextI();
        else if (a == "--flare-auto-sources")   s.autoSourcesEnable = true;
        else if (a == "--flare-light")
        {
            if (s.flareLightCount < kMaxFlareLights)
            {
                int k = s.flareLightCount++;
                // One value per statement: the order in which a constructor's arguments are
                // evaluated is unspecified (MSVC goes right to left), which swapped U and V
                // and reversed the colour.
                const float u = nextF(); const float v = nextF();
                const float cr = nextF(); const float cg = nextF(); const float cb = nextF();
                s.flareLightUV[k]    = Vec2(u, v);
                s.flareLightColor[k] = Vec3(cr, cg, cb);
            }
            else { std::fprintf(stderr, "Too many --flare-light (max %d)\n", kMaxFlareLights); return false; }
        }
        else if (a == "--grain")           s.grainEnable = true;
        else if (a == "--grain-strength")  s.grainStrength = nextF();
        else if (a == "--grain-clump")     s.grainClump = nextF();
        else if (a == "--grain-chroma")    s.grainChroma = nextF();
        else if (a == "--grain-seed")      s.grainSeed = static_cast<uint32_t>(nextI());
        else if (a == "--radiation")       { g_meta.radiation = std::fmax(nextF(), 0.0f); g_meta.setRadiation = true; }
        else if (a == "--tidal-ca")        { g_meta.tidal     = std::fmax(nextF(), 0.0f); g_meta.setTidal = true; }
        else if (a == "--thermal")         { g_meta.thermal   = std::fmax(nextF(), 0.0f); g_meta.setThermal = true; }
        else if (a == "--link")
        {   // a fixed link strength: the link effect at this max, following "one"
            s.linkEnable = true;
            s.linkMax    = std::fmax(nextF(), 0.0f);
            s.fxResponse[static_cast<int>(PostEffect::Link)] = PostResponseOf(kDriverOne);
        }
        else if (a == "--glitch-style")
        {
            const std::string m = nextS();
            if      (m == "physical") s.glitchStyle = PostProcessSettings::GlitchStyle::Physical;
            else if (m == "classic")  s.glitchStyle = PostProcessSettings::GlitchStyle::Classic;
            else if (m == "camera")   s.glitchStyle = PostProcessSettings::GlitchStyle::Camera;
            else { std::fprintf(stderr, "Unknown glitch style: %s\n", m.c_str()); return false; }
        }
        else if (a == "--lateral-ca")      { s.lateralCA = nextF(); s.lateralCAEnable = true; }
        else if (a == "--vignette")        { s.vignette = std::fmax(nextF(), 0.0f); s.vignetteEnable = true; }
        else if (a == "--vignette-fov")    { s.vignetteFovYDeg = nextF(); g_fovGiven = true; }
        else if (a == "--sensor-noise")    { s.sensorNoiseEnable = true; s.sensorGain = nextF(); }
        else if (a == "--read-noise")      s.sensorReadNoise = nextF();
        else if (a == "--stress-from-metadata") g_meta.enable = true;
        else if (a == "--radiation-dose")  g_meta.pin[kDriverDose] = std::fmax(nextF(), 0.0f);
        else if (a == "--tidal-peak")      g_meta.pin[kDriverTidalPeak] = std::fmax(nextF(), 0.0f);
        else if (a == "--crack-shear")     s.crackShear = std::clamp(nextF(), 0.0f, 10.0f);
        else if (a == "--crack-site")
        {
            const std::string m = nextS();
            if      (m == "lens")  s.crackSite = PostProcessSettings::CrackSite::LensElement;
            else if (m == "cover") s.crackSite = PostProcessSettings::CrackSite::CoverGlass;
            else { std::fprintf(stderr, "--crack-site: expected lens or cover, got '%s'\n", m.c_str()); return false; }
        }
        else if (a == "--fracture-axes")
        {
            const std::string v = nextS();
            size_t pos = 0;
            g_meta.axesGiven = 0;
            for (int k = 0; k < 4 && pos <= v.size(); ++k)
            {
                const size_t end = std::min(v.find(',', pos), v.size());
                const std::string e = v.substr(pos, end - pos);
                if (e == "radial")                g_meta.axes[k] = kFractureAxisRadial;
                else if (e == "-" || e.empty())   g_meta.axes[k] = kFractureAxisUnknown;
                else                              g_meta.axes[k] = std::strtof(e.c_str(), nullptr) * 3.14159265358979f / 180.0f;
                g_meta.axesGiven = k + 1;
                pos = end + 1;
            }
        }
        else if (a == "--vhs")
        {   // the recording medium: tape and head wear, following "one"
            s.vhsEnable = true;
            s.vhsWear   = std::clamp(nextF(), 0.0f, 4.0f);
            s.fxResponse[static_cast<int>(PostEffect::Vhs)] = PostResponseOf(kDriverOne);
        }
        else if (a == "--vhs-format")
        {
            const std::string m = nextS();
            if      (m == "ntsc") s.vhsFormat = PostProcessSettings::VhsFormat::NTSC;
            else if (m == "pal")  s.vhsFormat = PostProcessSettings::VhsFormat::PAL;
            else { std::fprintf(stderr, "--vhs-format: expected ntsc or pal, got '%s'\n", m.c_str()); return false; }
        }
        else if (a == "--vhs-speed")
        {
            const std::string m = nextS();
            if      (m == "sp") s.vhsSpeed = PostProcessSettings::VhsSpeed::SP;
            else if (m == "lp") s.vhsSpeed = PostProcessSettings::VhsSpeed::LP;
            else if (m == "ep" || m == "slp") s.vhsSpeed = PostProcessSettings::VhsSpeed::EP;
            else { std::fprintf(stderr, "--vhs-speed: expected sp, lp or ep, got '%s'\n", m.c_str()); return false; }
        }
        else if (a == "--vhs-display")
        {
            const std::string m = nextS();
            if      (m == "tv")  s.vhsDisplay = PostProcessSettings::VhsDisplay::TV;
            else if (m == "tbc") s.vhsDisplay = PostProcessSettings::VhsDisplay::LineTBC;
            else { std::fprintf(stderr, "--vhs-display: expected tv or tbc, got '%s'\n", m.c_str()); return false; }
        }
        else if (a == "--vhs-generations") s.vhsGenerations = std::clamp(nextI(), 1, 5);
        else if (a == "--vhs-tracking")    s.vhsTracking = std::clamp(nextF(), -1.0f, 1.0f);
        else if (a == "--vhs-tension")     s.vhsTension = nextF();
        else if (a == "--vhs-jitter")      s.vhsJitter = std::fmax(nextF(), 0.0f);
        else if (a == "--vhs-head-switch") s.vhsHeadSwitch = std::clamp(nextF(), 0.0f, 40.0f);
        else if (a == "--vhs-sharpness")   s.vhsSharpness = std::fmax(nextF(), 0.0f);
        else if (a == "--vhs-clog")        s.vhsHeadClog = std::clamp(nextF(), 0.0f, 1.0f);
        else if (a == "--vhs-noise")       s.vhsNoise = std::fmax(nextF(), 0.0f);
        else if (a == "--vhs-seed")        s.vhsSeed = static_cast<uint32_t>(std::strtoul(nextS().c_str(), nullptr, 10));
        else if (a == "--motion-prev")     g_motionPrev = nextS();
        else if (a == "--readout")         s.rsReadout = std::fmax(nextF(), 0.0f);
        else if (a == "--flux-range")      { s.driverMapping.fluxLo = nextF();  s.driverMapping.fluxHi = nextF(); }
        else if (a == "--tidal-range")     { s.driverMapping.tidalLo = nextF(); s.driverMapping.tidalHi = nextF(); }
        else if (a == "--temp-range")      { s.driverMapping.tempLo = nextF();  s.driverMapping.tempHi = nextF(); }
        else if (a == "--tidal-axis")
        {
            g_meta.setAxis    = true;
            s.tidalAxisEnable = true;
            s.tidalAxisAngle  = nextF() * 3.14159265358979f / 180.0f;
        }
        else if (a == "--stress-seed")     s.stressSeed = static_cast<uint32_t>(std::strtoul(nextS().c_str(), nullptr, 10));
        else if (a == "--frame")           { s.frameIndex = static_cast<uint32_t>(std::strtoul(nextS().c_str(), nullptr, 10)); g_meta.setFrame = true; }
        else { std::fprintf(stderr, "Unknown option: %s\n", a.c_str()); return false; }
    }
    if (missing) return false;
    if (g_sequence && (g_meta.setRadiation || g_meta.setTidal || g_meta.setThermal || g_meta.setFrame
                       || !std::isnan(g_meta.pin[kDriverDose]) || !std::isnan(g_meta.pin[kDriverTidalPeak])
                       || g_meta.axesGiven > 0 || !g_motionPrev.empty() || !g_pngPath.empty()))
    {
        std::fprintf(stderr, "--sequence: per-frame flags (--radiation, --tidal-ca, --thermal, --frame, --radiation-dose,\n"
                             "--tidal-peak, --fracture-axes, --motion-prev, --png) do not apply; use a drivers file\n");
        return false;
    }
    return true;
}

// The settings one frame is graded with. `track` = the sequence's drivers (null: this frame
// alone, from its header and the flags).
PostProcessSettings ResolveFrame(const PostProcessSettings& authored, const nlohmann::json& hdr,
                                 const std::string& inPath, const PostDriverTrack* track,
                                 PostFrameInput* inOut = nullptr)
{
    PostProcessSettings s = authored;
    VignetteFovFromHeader(hdr, s);
    PostFrameInput in;
    if (track)
    {
        PostDriverTrack t = *track;
        if (!t.frames.empty() && (g_meta.setRadiation || g_meta.setTidal || g_meta.setThermal))
        {   // a flag overrides this frame's driver in the file
            PostDriverSample& f = t.frames[std::min<size_t>(s.frameIndex, t.frames.size() - 1)];
            if (g_meta.setRadiation) f.v[static_cast<int>(PostDriverBase::Radiation)] = g_meta.radiation;
            if (g_meta.setTidal)     f.v[static_cast<int>(PostDriverBase::Tidal)]     = g_meta.tidal;
            if (g_meta.setThermal)   f.v[static_cast<int>(PostDriverBase::Thermal)]   = g_meta.thermal;
        }
        in = PostFrameInSequence(t, s, s.frameIndex);
    }
    else
    {
        const PostDriverSample smp = FrameSample(hdr, inPath, s);
        in = PostFrameAlone(smp, s, s.frameIndex, 0.0, g_meta.pin);
        if (g_meta.enable)
            std::printf("stress-from-metadata: radiation %.3f%s, tidal %.3f%s, thermal %.3f%s, axis %s (%.1f deg), frame %u\n",
                        in.drivers[kDriverRadiation], g_meta.setRadiation ? " (flag)" : "",
                        in.drivers[kDriverTidal], g_meta.setTidal ? " (flag)" : "",
                        in.drivers[kDriverThermal], g_meta.setThermal ? " (flag)" : "",
                        smp.axis == PostAxis::Screen ? "projected" : smp.axis == PostAxis::Radial ? "radial" : "not set",
                        smp.axis == PostAxis::Screen ? smp.axisRad * 180.0 / 3.14159265358979 : 0.0, s.frameIndex);
    }
    PostEventState& fr = in.events[static_cast<int>(PostEventKind::LensFracture)];
    for (int k = 0; k < g_meta.axesGiven; ++k)
        fr.axis[k] = g_meta.axes[k];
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
int RunSequence(const std::string& inDir, const std::string& outDir, const PostProcessSettings& authored,
                const char* argv0)
{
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
    if (!g_driversPath.empty())
    {
        nlohmann::json j;
        std::string err;
        if (!LoadJsonFile(g_driversPath, j, "--drivers") || !PostDriverTrackFromJson(j, track, &err))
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
        if (!g_driverArtPath.empty())
        {
            nlohmann::json art;
            std::string err;
            if (!LoadJsonFile(g_driverArtPath, art, "--driver-art") || !MergePostDriverArt(track, art, &err))
            {
                std::fprintf(stderr, "--driver-art: %s\n", err.c_str());
                return 1;
            }
        }
    }
    if (!g_writeDrivers.empty())
    {
        std::ofstream f(g_writeDrivers);
        f << PostDriverTrackToJson(track).dump(1) << "\n";
        if (!f) { std::fprintf(stderr, "Failed to write '%s'\n", g_writeDrivers.c_str()); return 1; }
    }

    const int last = g_last < 0 ? static_cast<int>(files.size()) - 1 : std::min(g_last, static_cast<int>(files.size()) - 1);
    const int first = std::min(g_first, last);
    std::printf("Sequence: %zu frames in '%s', grading %d..%d at %.4g fps (%s drivers)%s\n", files.size(), inDir.c_str(),
                first, last, track.fps, g_driversPath.empty() ? "EXR telemetry" : "file", g_gpu ? " on the GPU" : "");

    std::unique_ptr<HeadlessGpuPost> gpu;
    if (g_gpu)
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
            PostProcessSettings r = ResolveFrame(s, hdrs[i], files[i], &track, &in);
            if (!g_noMotion && i > 0) ApplyMotionPrev(hdrs[i], hdrs[i - 1], r);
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
            if (!WriteOutputs(g_format != "png" ? stem + ".exr" : "", g_format != "exr" ? stem + ".png" : "", w, h, raw, graded, r.frameIndex))
            { ++failed; break; }
            const int n = ++done;
            std::lock_guard<std::mutex> lk(printMx);
            if (g_printResolved) PrintResolved(r, in);
            if (n % 24 == 0 || i == last) std::printf("  %d / %d frames\n", n, last - first + 1);
        }
    };
    const int jobs = gpu ? 1 : g_jobs;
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
    std::string inPath, outPath;
    PostProcessSettings s;
    // --effects first, whatever its position: every other flag overrides the file.
    for (int i = 1; i + 1 < argc; ++i)
        if (std::string(argv[i]) == "--effects" && !LoadEffects(argv[i + 1], s))
            return 1;
    if (!ParseArgs(argc, argv, inPath, outPath, s))
    {
        PrintUsage();
        return 1;
    }
    if (g_sequence)
        return RunSequence(inPath, outPath, s, argv[0]);

    if (SamePath(inPath, outPath) || (!g_pngPath.empty() && SamePath(inPath, g_pngPath)))
    {
        std::fprintf(stderr, "Refusing to write over the input '%s': choose a different output path.\n",
                     inPath.c_str());
        return 1;
    }

    PostDriverTrack track;
    if (!g_driversPath.empty())
    {
        nlohmann::json j;
        std::string err;
        if (!LoadJsonFile(g_driversPath, j, "--drivers") || !PostDriverTrackFromJson(j, track, &err))
        {
            std::fprintf(stderr, "--drivers: %s\n", err.c_str());
            return 1;
        }
    }

    const nlohmann::json hdr = ReadHeader(inPath);
    if (g_meta.enable && hdr.is_null())
    {
        std::fprintf(stderr, "--stress-from-metadata: '%s' has no JSON header\n", inPath.c_str());
        return 1;
    }
    PostFrameInput in;
    PostProcessSettings r = ResolveFrame(s, hdr, inPath, g_driversPath.empty() ? nullptr : &track, &in);
    if (!g_motionPrev.empty() && !ApplyMotionPrev(hdr, ReadHeader(g_motionPrev), r))
        std::fprintf(stderr, "--motion-prev: no camera header in '%s' or '%s' (rolling shutter off)\n",
                     inPath.c_str(), g_motionPrev.c_str());
    if (g_printResolved) PrintResolved(r, in);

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
    if (g_gpu)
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

    if (!WriteOutputs(outPath, g_pngPath, w, h, raw, graded, r.frameIndex))
        return 1;
    std::printf("Wrote %s (%ux%u): base=raw(linear), layer 'post'=graded\n",
                outPath.c_str(), w, h);
    return 0;
}
