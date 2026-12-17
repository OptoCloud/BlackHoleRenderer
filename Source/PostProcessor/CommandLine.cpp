#include "PostProcessor/CommandLine.h"

#include "PostProcessCore/DisplayEncode.h"
#include "Utils/CliDecimal.h"

#include <CLI/CLI.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <map>
#include <optional>
#include <sstream>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace bhr::post {

namespace {

constexpr float kDegToRad = 3.14159265358979f / 180.0f;

// Negative values are raised to 0 (the hand-written parser's std::fmax(x, 0)).
CLI::Validator NonNegative()
{
    return CLI::Validator(
        [](std::string& v) -> std::string {
            double x = 0.0;
            if (!CLI::detail::lexical_cast(v, x)) return "Value " + v + " is not a number";
            if (!(x >= 0.0)) v = "0";
            return {};
        },
        ">=0", "NonNegative");
}

// One of a fixed set of names, case-sensitive like the hand-written parser; the value
// becomes the enum's number for CLI11 to store.
template <class E>
CLI::Validator Choice(std::vector<std::pair<std::string, E>> choices)
{
    std::string names;
    for (const auto& c : choices) names += (names.empty() ? "" : "|") + c.first;
    return CLI::Validator(
        [choices, names](std::string& v) -> std::string {
            for (const auto& [name, e] : choices)
                if (v == name)
                {
                    v = std::to_string(static_cast<std::underlying_type_t<E>>(e));
                    return {};
                }
            return "'" + v + "' is not one of " + names;
        },
        names, "Choice");
}

// --fracture-axes A0,A1,A2,A3: degrees, "radial" or "-" (unknown); up to four entries.
void ParseFractureAxes(const std::string& v, PostMetaStress& m)
{
    size_t pos = 0;
    m.axesGiven = 0;
    for (int k = 0; k < 4 && pos <= v.size(); ++k)
    {
        const size_t end = std::min(v.find(',', pos), v.size());
        const std::string e = v.substr(pos, end - pos);
        if (e == "radial")              m.axes[k] = kFractureAxisRadial;
        else if (e == "-" || e.empty()) m.axes[k] = kFractureAxisUnknown;
        else                            m.axes[k] = std::strtof(e.c_str(), nullptr) * kDegToRad;
        m.axesGiven = k + 1;
        pos = end + 1;
    }
}

// --format, --picture, --colorspace and the nits into r.format, r.picture, r.exrOut and
// r.pictureOut; "" or the error.
std::string ResolvePicture(PostCommandLine& r, const std::string& formatArg, bool formatGiven, const std::string& colorArg,
                           bool colorGiven, float paperWhite, float peak)
{
    std::optional<image::PictureFormat> picFormat;
    bool exr = false;
    if (formatGiven)
    {
        size_t start = 0;
        while (start <= formatArg.size())
        {
            const size_t end = std::min(formatArg.find('+', start), formatArg.size());
            const std::string token = formatArg.substr(start, end - start);
            if (token == "exr")
                exr = true;
            else if (token == "both")
            {
                exr = true;
                picFormat = image::PictureFormat::Png;
            }
            else if (const auto f = image::ParsePictureFormat(token))
                picFormat = f;
            else
                return "--format: unknown '" + token + "' (png, tiff, jxl, avif, exr, both, or F+exr)";
            start = end + 1;
        }
    }
    if (colorGiven)
    {
        const auto c = image::ParseColorSpace(colorArg);
        if (!c)
            return "--colorspace: unknown '" + colorArg
                   + "' (srgb, display-p3, lin-rec709, lin-rec2020, rec2020-pq, rec2020-hlg, scrgb)";
        r.picture.color = *c;
    }
    if (peak < paperWhite)
        return "--peak must be at least --paper-white";
    r.picture.levels = {.paperWhiteNits = paperWhite, .peakNits = peak};
    r.picture.format = picFormat.value_or(image::PictureFormat::Png);

    bool writesPicture = false;
    if (r.sequence)
    {
        if (!r.picturePath.empty())
            return "--sequence: --picture does not apply; --format picks the picture written per frame";
        r.format = exr ? (picFormat ? SequenceFormat::Both : SequenceFormat::Exr) : SequenceFormat::Picture;
        writesPicture = r.format != SequenceFormat::Exr;
    }
    else
    {
        if (exr)
            return "--format exr / both: --sequence only (a single frame's EXR is its output path)";
        if (image::PictureFormatFromPath(r.outPath))
            r.pictureOut = r.outPath;   // the output is the picture
        else
        {
            r.exrOut = r.outPath;
            if (!r.picturePath.empty())
                r.pictureOut = r.picturePath;
            else if (picFormat)
                r.pictureOut = image::PicturePathBeside(r.outPath, *picFormat);
        }
        if (!r.pictureOut.empty())
        {
            const auto f = image::PictureFormatFromPath(r.pictureOut);
            if (!f)
                return "--picture: '" + r.pictureOut + "' has no picture extension (.png, .tif, .jxl, .avif)";
            r.picture.format = *f;
            if (!r.pngPath.empty())
                return "--png is the 8-bit legacy picture; with a display picture (--picture, a picture output) "
                       "give only one";
            writesPicture = true;
        }
    }
    if (writesPicture)
    {
        if (const std::string_view why = image::Unsupported(r.picture.format, r.picture.color); !why.empty())
            return std::string(why);
    }
    const image::ColorSpaceInfo& ci = image::Info(r.picture.color);
    r.picture.floatSamples = (ci.transfer == image::Transfer::Linear || ci.floatOnly)
                             && (r.picture.format == image::PictureFormat::Tiff || r.picture.format == image::PictureFormat::Jxl);
    return {};
}

PostCommandLineExit Exit(int code, std::string out, std::string err = {})
{
    return PostCommandLineExit{code, std::move(out), std::move(err)};
}

constexpr std::string_view kFooter =
    "Sequence (--sequence): drivers from --drivers, else from every frame's EXR telemetry (+ --driver-art);\n"
    "rolling shutter from the previous frame's camera unless --no-motion.\n"
    "\n"
    "Camera stress: each strength 0..1+, 0 = off; ~0.3-0.5 tasteful, 1 severe. --radiation, --tidal-ca\n"
    "and --thermal set this frame's DRIVERS (the default responses pass them straight through: max 1 x\n"
    "driver); --radiation-dose and --tidal-peak pin the history.\n"
    "--glitch-style: physical (default) | classic (the original banding, dropouts and garbage rectangles,\n"
    "all from --thermal) | camera (the classic look from causes inside the camera, never --link: tidal ->\n"
    "defocus, astigmatism along the tidal axis, lens cracks that split the image; thermal -> readout\n"
    "banding, dark current, noise, blooming + clipping; radiation -> row, bank and register upsets held\n"
    "until a watchdog reset; dose -> hot pixels, dead/stuck pixels, defect columns). With physical,\n"
    "--radiation also causes register upsets: a gain / black level / ADC bit step held for frames, then a\n"
    "black reset frame.\n"
    "\n"
    "--stress-from-metadata mapping (monotone, saturating at 1.5):\n"
    "  radiation = clamp(log10(F/F0) / log10(F1/F0), 0, 1.5)  F = radiationFlux_Wm2\n"
    "  tidal-ca  = clamp(log10(g/G0) / log10(G1/G0), 0, 1.5)  g = tidal_g\n"
    "  thermal   = clamp((T - T0) / (T1 - T0), 0, 1.5)       T = temperatureK\n"
    "  tidal-axis = the world tidalAxis projected on the camera's right/up plane (radial when it points\n"
    "  within ~11 deg of the view axis). Also g-load = log map of properAccel_g over 1 .. 100 g,\n"
    "  speed = speedLocal, thrust.\n"
    "\n"
    "The input EXR is never modified; the output path must differ from it.";

} // namespace

PostCommandLineResult ParsePostArgs(std::span<const char* const> args, const PostEffectsLoader& loadEffects)
{
    using PS = PostProcessSettings;

    CLI::App app{"PostProcessor - shared CPU post-process grade (tone map, bloom, lens flare, film grain)",
                 "PostProcessor"};
    app.usage("PostProcessor <input.exr> <output.exr> [options]\n"
              "       PostProcessor --sequence <in_dir> <out_dir> [options]   (every *.exr in in_dir, in name order)");
    app.footer(std::string(kFooter));
    // A repeated option keeps its last value, as the hand-written parser did.
    app.option_defaults()->multi_option_policy(CLI::MultiOptionPolicy::TakeLast);
    app.get_formatter()->column_width(32);
    app.get_formatter()->enable_footer_formatting(false);
    app.get_formatter()->description_paragraph_width(100);

    PostCommandLine r;
    PS& s = r.settings;
    PostMetaStress& m = r.meta;

    // Options are applied in the order they are defined here, so --effects comes first and
    // every flag below overrides the file.
    std::string g = "Effects and drivers";
    app.add_option_function<std::string>("--effects",
        [&](const std::string& path) {
            const std::string err = loadEffects ? loadEffects(path, s) : std::string("no loader");
            if (!err.empty()) throw CLI::ValidationError("--effects", err);
        },
        "The grade as JSON: a post settings object, or a file holding one under \"post\" (timeline, user "
        "settings) or \"livePost\". Every effect: enable, max, response to the drivers; events (lens fracture "
        "by time or by threshold). Flags below override it")->option_text("FILE")->group(g);
    app.add_option("--drivers", r.driversPath,
        "Per-frame drivers ({\"fps\":24,\"frames\":[{\"radiation\":..,\"tidal\":..,\"thermal\":..,\"gload\":..,"
        "\"speed\":..,\"thrust\":..,\"axis\":rad|\"radial\"}]} or a bare array of frames). --frame N picks the "
        "frame; its history (peaks, dose, events) is replayed from frame 0, so a frame graded alone equals the "
        "same frame of a --sequence grade")->option_text("FILE")->group(g);
    app.add_option("--driver-art", r.driverArtPath,
        "--sequence without --drivers: values in this drivers file (per frame, its last frame repeating) "
        "override the ones from the EXR telemetry")->option_text("FILE")->group(g);
    app.add_option("--write-drivers", r.writeDrivers, "--sequence: save the drivers used (fps, frames) and continue")
        ->option_text("FILE")->group(g);
    app.add_flag("--print-resolved", r.printResolved,
        "Print this frame's resolved strengths as the equivalent direct strength flags (--radiation, "
        "--tidal-ca, --thermal, --link, ...)")->group(g);

    g = "Sequence";
    app.add_flag("--sequence", r.sequence, "Grade every *.exr of the input directory into the output directory")
        ->group(g);
    std::string formatArg;
    auto* formatOpt = app.add_option("--format", formatArg,
        "The display picture's format: png (16-bit), tiff, jxl or avif (an AVIF build only). --sequence: what "
        "is written per frame, a picture format, exr (the input carried through) or both (png+exr), or "
        "F+exr. A single frame: writes the picture beside an EXR output")
        ->option_text("F")->default_str("png")->group(g);
    app.add_option("--first", r.first, "First frame (default 0; negative is 0)")
        ->transform(CLI::Bound(0, std::numeric_limits<int>::max()))->option_text("N")->group(g);
    app.add_option("--last", r.last, "Last frame (default: the last one)")->option_text("N")->group(g);
    app.add_option("--jobs", r.jobs, "Frames graded at once (CPU; each also uses the thread pool)")
        ->transform(CLI::Bound(1, 64))->capture_default_str()->group(g);
    app.add_flag("--no-motion", r.noMotion, "No rolling-shutter skew")->group(g);

    g = "Tone map / exposure";
    app.add_option("--exposure", s.exposureEV, "Exposure stops")->capture_default_str()->group(g);
    app.add_option("--tonemap", s.tonemap, "Tone map operator")
        ->transform(Choice<TonemapOperator>({
            {"none", TonemapOperator::None}, {"reinhard", TonemapOperator::Reinhard},
            {"aces", TonemapOperator::ACES}, {"agx", TonemapOperator::AgX}}))
        ->default_str("aces")->group(g);
    app.add_option("--picture", r.picturePath,
        "Also write the graded picture to this display file (.png, .tif, .jxl, .avif); an output path with "
        "one of those extensions is the picture itself")->option_text("PATH")->group(g);
    std::string colorArg;
    auto* colorOpt = app.add_option("--colorspace", colorArg,
        "The picture's colour space: srgb (default), display-p3, lin-rec709, lin-rec2020, rec2020-pq, "
        "rec2020-hlg, scrgb (TIFF / JPEG XL float)")->option_text("NAME")->group(g);
    float paperWhite = 203.0f, peak = 1000.0f;
    app.add_option("--paper-white", paperWhite, "Nits of picture white for rec2020-pq, rec2020-hlg and scrgb")
        ->check(CLI::Range(10.0, 1000.0))->capture_default_str()->group(g);
    app.add_option("--peak", peak, "Peak nits of an HDR picture; the tone map rolls off to peak / paper white")
        ->check(CLI::Range(80.0, 10000.0))->capture_default_str()->group(g);
    app.add_option("--png", r.pngPath, "Also write an 8-bit PNG of the graded layer, gamma-encoded with --gamma "
        "(legacy; --picture writes a tagged 16-bit PNG)")->option_text("PATH")->group(g);
    auto* gammaOpt = app.add_option("--gamma", s.gamma,
        "Gamma encode of --png, <=0 to disable; for a display picture an extra gamma before the colour "
        "space's curve (1 unless given)")->capture_default_str()->group(g);
    app.add_flag("--gpu", r.gpu,
        "Grade on the GPU (the live chain; Vulkan 1.3, BHR_GPU=<name> picks the device). The CPU grade "
        "(default) is the export reference: the GPU matches it to about one half-float step, except auto "
        "flare sources, image ghosts and crack-face scatter, which it leaves out (printed when used)")->group(g);

    g = "Bloom";
    app.add_flag_callback("--no-bloom", [&s] { s.bloomEnable = false; }, "Disable bloom (on by default)")->group(g);
    app.add_option("--bloom-intensity", s.bloomIntensity, "Bloom intensity")->capture_default_str()->group(g);
    app.add_option("--bloom-model", s.bloomMode,
        "lens: image convolved with the lens PSF, a glare halo plus the diffraction spikes; "
        "pyramid: bright-pass mips")
        ->transform(Choice<PS::BloomMode>({
            {"lens", PS::BloomMode::Lens}, {"pyramid", PS::BloomMode::Pyramid}}))
        ->default_str("lens")->group(g);
    app.add_option("--bloom-halo", s.bloomHaloRadius, "lens: glare halo core radius, frame heights")
        ->capture_default_str()->group(g);
    app.add_option("--bloom-threshold", s.bloomThreshold, "pyramid: threshold")->capture_default_str()->group(g);
    app.add_option("--bloom-knee", s.bloomKnee, "pyramid: soft-knee half-width")->capture_default_str()->group(g);
    app.add_option("--bloom-scatter", s.bloomScatter, "pyramid: upsample energy scatter")->capture_default_str()->group(g);

    g = "Lens flare (physically based: diffraction starburst + lens ghosts)";
    app.add_flag_callback("--flare", [&s] { s.flareEnable = true; }, "Enable (off by default)")->group(g);
    app.add_option("--flare-intensity", s.flareIntensity, "Master mix")->capture_default_str()->group(g);
    app.add_option("--aperture-blades", s.apertureBlades, "Iris blade count, 0 = round")->capture_default_str()->group(g);
    app.add_option("--aperture-rotation", s.apertureRotation, "Iris rotation, radians")->capture_default_str()->group(g);
    app.add_option("--aperture-roundness", s.apertureRoundness, "0 = polygon .. 1 = circle")->capture_default_str()->group(g);
    app.add_option("--aperture-curvature", s.apertureCurvature, "Blade bulge 0..1")->capture_default_str()->group(g);
    app.add_flag_callback("--no-diffraction", [&s] { s.diffractionEnable = false; }, "Disable the starburst")->group(g);
    app.add_option("--diffraction-scale", s.diffractionScale, "Streak size")->capture_default_str()->group(g);
    app.add_option("--diffraction-strength", s.diffractionStrength, "Starburst strength")->capture_default_str()->group(g);
    app.add_option("--diffraction-softness", s.diffractionSoftness,
        "Aberration blur of the spikes, grows with radius (0 = ideal lens)")->capture_default_str()->group(g);
    app.add_option_function<float>("--lens-dust", [&s](float v) { s.lensDustEnable = true; s.lensDust = v; },
        "Enable dust on the front element, amount (1 = ~2000 grains)")->option_text("V")->group(g);
    app.add_option_function<float>("--lens-smudge", [&s](float v) { s.lensSmudgeEnable = true; s.lensSmudge = v; },
        "Enable fingerprint smudges on the front element, strength")->option_text("V")->group(g);
    app.add_option("--lens-dirt-seed", s.lensDirtSeed, "Which dust / smudge pattern")->capture_default_str()->group(g);
    app.add_flag_callback("--no-ghosts", [&s] { s.ghostsEnable = false; }, "Disable lens ghosts")->group(g);
    app.add_option("--ghost-strength", s.ghostStrength, "Ghost strength")->capture_default_str()->group(g);
    app.add_option("--ghost-source", s.ghostSource,
        "image: every ghost of the whole image, flipped and scaled through the centre and iris-blurred; "
        "points: ghosts of the point lights only")
        ->transform(Choice<PS::GhostSource>({
            {"image", PS::GhostSource::Image}, {"points", PS::GhostSource::Points}}))
        ->default_str("image")->group(g);
    app.add_option("--ghost-dispersion", s.ghostDispersion, "Coating tint spread")->capture_default_str()->group(g);
    std::vector<std::array<float, 5>> flareLights;
    app.add_option("--flare-light", flareLights,
        "Add an explicit point light (repeatable, at most " + std::to_string(kMaxFlareLights) + "). Ghosts and "
        "the starburst come ONLY from these point emitters")
        ->option_text("U V R G B")->multi_option_policy(CLI::MultiOptionPolicy::TakeAll)->group(g);
    app.add_flag_callback("--flare-auto-sources", [&s] { s.autoSourcesEnable = true; },
        "Also auto-detect UNRESOLVED point sources in the HDR (off by default; extended/elongated light "
        "is rejected)")->group(g);
    app.add_option("--flare-threshold", s.sourceThreshold, "Auto-source luminance cutoff")->capture_default_str()->group(g);
    app.add_option("--flare-sources", s.maxAutoSources, "Max auto sources")->capture_default_str()->group(g);
    app.add_option_function<float>("--anamorphic-streak", [&s](float v) { s.anamorphicStreak = v; s.anamorphicEnable = true; },
        "Horizontal blue streak strength, 0 = off (default 0)")->option_text("V")->group(g);
    app.add_option("--streak-length", s.streakLength, "Streak half-width in frame heights")->capture_default_str()->group(g);

    g = "Film grain";
    app.add_flag_callback("--grain", [&s] { s.grainEnable = true; }, "Enable (off by default)")->group(g);
    app.add_option("--grain-strength", s.grainStrength, "Grain strength")->capture_default_str()->group(g);
    app.add_option("--grain-clump", s.grainClump, "Cluster size, >1 coarser")->capture_default_str()->group(g);
    app.add_option("--grain-chroma", s.grainChroma, "Chroma noise fraction")->capture_default_str()->group(g);
    app.add_option("--grain-seed", s.grainSeed, "Grain seed")->capture_default_str()->group(g);

    g = "Camera realism (all off by default)";
    app.add_option_function<float>("--lateral-ca", [&s](float v) { s.lateralCA = v; s.lateralCAEnable = true; },
        "Lens lateral colour: R-B split at the frame corner, px per 1080 rows")->option_text("PX")->group(g);
    app.add_option_function<float>("--vignette", [&s](float v) { s.vignette = v; s.vignetteEnable = true; },
        "Natural cos^4 falloff, 0..1 mix of the full law")->transform(NonNegative())->option_text("V")->group(g);
    app.add_option_function<float>("--vignette-fov", [&](float v) { s.vignetteFovYDeg = v; r.fovGiven = true; },
        "Vertical field of view for it (default: the render's own camera.fovYDeg from the EXR header, else 60)")
        ->option_text("DEG")->group(g);
    app.add_option_function<float>("--sensor-noise", [&s](float v) { s.sensorNoiseEnable = true; s.sensorGain = v; },
        "Digital sensor shot + read noise at this ISO gain over base (1 = clean base ISO, 8 = ISO ~800, "
        "32 = very noisy)")->option_text("GAIN")->group(g);
    app.add_option("--read-noise", s.sensorReadNoise, "Read noise, electrons rms")->capture_default_str()->group(g);

    g = "Camera stress and failure (see below)";
    app.add_option_function<float>("--radiation", [&m](float v) { m.radiation = v; m.setRadiation = true; },
        "Particle hits: hot pixels, tracks, small blooms (HDR, pre-tonemap)")->transform(NonNegative())->option_text("S")->group(g);
    app.add_option_function<float>("--tidal-ca", [&m](float v) { m.tidal = v; m.setTidal = true; },
        "Tidal chromatic aberration, R out / B in (HDR, pre-tonemap)")->transform(NonNegative())->option_text("S")->group(g);
    app.add_option_function<float>("--tidal-axis",
        [&](float v) { m.setAxis = true; s.tidalAxisEnable = true; s.tidalAxisAngle = v * kDegToRad; },
        "Make --tidal-ca an anisotropic stretch along this screen axis (0 = +x, counter-clockwise; "
        "default radial)")->option_text("DEG")->group(g);
    app.add_option_function<float>("--thermal", [&m](float v) { m.thermal = v; m.setThermal = true; },
        "Hot sensor (physical style): raised grainy dark floor, hot and dead pixels, blinking pixels, row "
        "noise and a drifting supply band. Also drives --link unless that is given")
        ->transform(NonNegative())->option_text("S")->group(g);
    app.add_option_function<float>("--link",
        [&s](float v) {   // a fixed link strength: the link effect at this max, following "one"
            s.linkEnable = true;
            s.linkMax = v;
            s.fxResponse[static_cast<int>(PostEffect::Link)] = PostResponseOf(kDriverOne);
        },
        "Transport + codec failures (physical style): lost, repeated and zeroed lines, sheared and rolled "
        "frames, Bayer colour slips, lost H.264 slices that smear until the keyframe, JPEG desync")
        ->transform(NonNegative())->option_text("S")->group(g);
    app.add_option("--glitch-style", s.glitchStyle, "Glitch look (see below)")
        ->transform(Choice<PS::GlitchStyle>({
            {"physical", PS::GlitchStyle::Physical}, {"classic", PS::GlitchStyle::Classic},
            {"camera", PS::GlitchStyle::Camera}}))
        ->default_str("physical")->group(g);
    app.add_option_function<float>("--radiation-dose", [&m](float v) { m.pin[kDriverDose] = v; },
        "Camera style: radiation integrated so far, strength x seconds (permanent damage grows with it; "
        "default 8 x --radiation)")->transform(NonNegative())->option_text("D")->group(g);
    app.add_option_function<float>("--tidal-peak", [&m](float v) { m.pin[kDriverTidalPeak] = v; },
        "Camera style: highest tidal strength so far (cracks stay open; default the current --tidal-ca)")
        ->transform(NonNegative())->option_text("P")->group(g);
    app.add_option_function<std::string>("--fracture-axes", [&m](const std::string& v) { ParseFractureAxes(v, m); },
        "Camera style: screen tidal axis when each crack formed (history; keeps the cracks fixed), degrees "
        "like --tidal-axis; \"radial\" = tension along the view, \"-\" = unknown (current axis)")
        ->option_text("A0,A1,A2,A3")->group(g);
    app.add_option("--crack-shear", s.crackShear, "Camera style: scale of the image shift between cracked fragments")
        ->transform(CLI::Bound(0.0f, 10.0f))->capture_default_str()->group(g);
    app.add_option("--crack-site", s.crackSite,
        "Camera style: which glass cracks: a lens element near the stop (lens: no visible line, displaced "
        "copies of the frame and flare) or the flat cover glass over the sensor (cover: soft lines)")
        ->transform(Choice<PS::CrackSite>({
            {"lens", PS::CrackSite::LensElement}, {"cover", PS::CrackSite::CoverGlass}}))
        ->default_str("lens")->group(g);
    app.add_option("--motion-prev", r.motionPrev,
        "Camera style: the previous frame's render; its camera header gives the rotation for "
        "rolling-shutter skew")->option_text("EXR")->group(g);
    app.add_option("--readout", s.rsReadout, "Camera style: readout time / frame time when cool (it triples at thermal 1)")
        ->transform(NonNegative())->capture_default_str()->group(g);
    app.add_option("--stress-seed", s.stressSeed, "Per-frame randomness seed")->capture_default_str()->group(g);
    app.add_option_function<uint32_t>("--frame", [&](uint32_t v) { s.frameIndex = v; m.setFrame = true; },
        "Frame index, also animates grain + stress (default 0)")->option_text("N")->group(g);

    g = "VHS (the recording medium, last in the chain; every stage simulated as signals)";
    app.add_option_function<float>("--vhs",
        [&s](float v) {   // the recording medium: tape and head wear, following "one"
            s.vhsEnable = true;
            s.vhsWear = v;
            s.fxResponse[static_cast<int>(PostEffect::Vhs)] = PostResponseOf(kDriverOne);
        },
        "Enable, tape and head wear W (0 off, 0.05 nearly fresh .. 1 worn .. 2 wrecked)")
        ->transform(CLI::Bound(0.0f, 4.0f))->option_text("W")->group(g);
    app.add_option("--vhs-format", s.vhsFormat, "ntsc | pal")
        ->transform(Choice<PS::VhsFormat>({
            {"ntsc", PS::VhsFormat::NTSC}, {"pal", PS::VhsFormat::PAL}}))
        ->default_str("ntsc")->group(g);
    app.add_option("--vhs-speed", s.vhsSpeed, "sp | lp | ep (slp): narrower tracks, more noise and crosstalk")
        ->transform(Choice<PS::VhsSpeed>({
            {"sp", PS::VhsSpeed::SP}, {"lp", PS::VhsSpeed::LP}, {"ep", PS::VhsSpeed::EP}, {"slp", PS::VhsSpeed::EP}}))
        ->default_str("sp")->group(g);
    app.add_option("--vhs-generations", s.vhsGenerations, "1 = the original tape, 2 = a dub of it, ...")
        ->transform(CLI::Bound(1, 5))->capture_default_str()->group(g);
    app.add_option("--vhs-tracking", s.vhsTracking, "Tracking control: head off the track centre, x track pitch")
        ->transform(CLI::Bound(-1.0f, 1.0f))->capture_default_str()->group(g);
    app.add_option("--vhs-tension", s.vhsTension, "Record/play tape tension mismatch (skew), x default")
        ->capture_default_str()->group(g);
    app.add_option("--vhs-jitter", s.vhsJitter, "Drum and motor time base error, x default")
        ->transform(NonNegative())->capture_default_str()->group(g);
    app.add_option("--vhs-head-switch", s.vhsHeadSwitch, "Head switch, lines before vertical sync")
        ->transform(CLI::Bound(0.0f, 40.0f))->capture_default_str()->group(g);
    app.add_option("--vhs-sharpness", s.vhsSharpness, "Playback detail enhancer")
        ->transform(NonNegative())->capture_default_str()->group(g);
    app.add_option("--vhs-clog", s.vhsHeadClog, "Second video head clogged with oxide, 0..1")
        ->transform(CLI::Bound(0.0f, 1.0f))->capture_default_str()->group(g);
    app.add_option("--vhs-noise", s.vhsNoise, "Tape and head noise, x default")
        ->transform(NonNegative())->capture_default_str()->group(g);
    app.add_option("--vhs-display", s.vhsDisplay, "tv (the set's horizontal PLL) | tbc (line time base corrector)")
        ->transform(Choice<PS::VhsDisplay>({
            {"tv", PS::VhsDisplay::TV}, {"tbc", PS::VhsDisplay::LineTBC}}))
        ->default_str("tv")->group(g);
    app.add_option("--vhs-seed", s.vhsSeed, "Decks and tape; the frame index (--frame) picks the fields")
        ->capture_default_str()->group(g);

    g = "Stress from the render's own telemetry (EXR header written by --render-still/-sequence)";
    app.add_flag("--stress-from-metadata", m.enable,
        "Set --radiation, --tidal-ca (+ --tidal-axis), --thermal and --frame from the input's "
        "\"telemetry\"/\"camera\"/\"job\" metadata. Explicit --radiation/--tidal-ca/--tidal-axis/--thermal/"
        "--frame win")->group(g);
    std::array<float, 2> flux{}, tidalRange{}, temp{};
    auto* fluxOpt = app.add_option("--flux-range", flux, "W/m2 (default 1361 1e7: solar constant at Earth .. ~7000 suns)")
                        ->option_text("F0 F1")->group(g);
    auto* tidalOpt = app.add_option("--tidal-range", tidalRange, "Earth g (default 0.01 10)")->option_text("G0 G1")->group(g);
    auto* tempOpt = app.add_option("--temp-range", temp, "K (default 330 500: electronics hot .. solder failing)")
                        ->option_text("T0 T1")->group(g);

    app.add_option("input", r.inPath, "Input EXR (with --sequence: the input directory)")->required();
    app.add_option("output", r.outPath, "Output EXR (with --sequence: the output directory)")->required();

    if (args.size() <= 1)
        return Exit(1, app.help());
    try
    {
        std::vector<std::string> decimalStorage;
        const std::vector<const char*> decimal = DecimalIntegers(app, args, decimalStorage);
        app.parse(static_cast<int>(decimal.size()), decimal.data());
    }
    catch (const CLI::ParseError& e)
    {
        std::ostringstream out, err;
        const int code = app.exit(e, out, err);
        std::string msg = err.str();
        while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r')) msg.pop_back();
        return Exit(code == static_cast<int>(CLI::ExitCodes::Success) ? 0 : 1, out.str(), std::move(msg));
    }

    // The lights add to the ones of the --effects file.
    if (static_cast<size_t>(s.flareLightCount) + flareLights.size() > static_cast<size_t>(kMaxFlareLights))
        return Exit(1, {}, "Too many --flare-light (max " + std::to_string(kMaxFlareLights) + ")");
    for (const auto& [u, v, cr, cg, cb] : flareLights)
    {
        const int k = s.flareLightCount++;
        s.flareLightUV[k]    = Vec2(u, v);
        s.flareLightColor[k] = Vec3(cr, cg, cb);
    }
    if (*fluxOpt)  { s.driverMapping.fluxLo = flux[0];        s.driverMapping.fluxHi = flux[1]; }
    if (*tidalOpt) { s.driverMapping.tidalLo = tidalRange[0]; s.driverMapping.tidalHi = tidalRange[1]; }
    if (*tempOpt)  { s.driverMapping.tempLo = temp[0];        s.driverMapping.tempHi = temp[1]; }

    if (r.sequence && (m.setRadiation || m.setTidal || m.setThermal || m.setFrame
                       || !std::isnan(m.pin[kDriverDose]) || !std::isnan(m.pin[kDriverTidalPeak])
                       || m.axesGiven > 0 || !r.motionPrev.empty() || !r.pngPath.empty()))
    {
        return Exit(1, {}, "--sequence: per-frame flags (--radiation, --tidal-ca, --thermal, --frame, --radiation-dose,\n"
                           "--tidal-peak, --fracture-axes, --motion-prev, --png) do not apply; use a drivers file");
    }
    if (std::string err = ResolvePicture(r, formatArg, formatOpt->count() > 0, colorArg, colorOpt->count() > 0, paperWhite, peak); !err.empty())
        return Exit(1, {}, std::move(err));
    // A display picture is encoded by its colour space: the grade's own gamma is neutral unless
    // asked for, and an HDR space gets the highlights up to its peak.
    const bool picture = r.sequence ? r.format != SequenceFormat::Exr : !r.pictureOut.empty();
    if (picture && gammaOpt->count() == 0)
        s.gamma = 1.0f;
    if (picture && image::Info(r.picture.color).hdr)
        s.displayHeadroom = DisplayHeadroom(peak, paperWhite);
    return r;
}

} // namespace bhr::post
