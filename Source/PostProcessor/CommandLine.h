#pragma once

// PostProcessor/CommandLine.h - the PostProcessor's command line, parsed without side
// effects (the --effects file is read through a callback) so the tests can run it. The
// option set and its help text live in CommandLine.cpp (CLI11); run
// `PostProcessor --help` for the list.

#include "Assets/ImageWrite.h"
#include "PostProcessCore/PostEffectTypes.h"
#include "PostProcessCore/PostSettings.h"

#include <array>
#include <functional>
#include <limits>
#include <span>
#include <string>
#include <variant>

namespace bhr::post {

// The per-frame stress flags (they set this frame's drivers) and --stress-from-metadata.
struct PostMetaStress
{
    bool enable = false;   // --stress-from-metadata
    // Which stress flags were given explicitly (they override the metadata).
    bool setRadiation = false, setTidal = false, setAxis = false, setThermal = false, setFrame = false;
    float radiation = 0.0f, tidal = 0.0f, thermal = 0.0f;
    std::array<float, kPostDriverCount> pin = MakeUnpinned();   // --radiation-dose / --tidal-peak (NaN = not given)
    int axesGiven = 0;                                          // --fracture-axes entries
    std::array<float, 4> axes = {kFractureAxisUnknown, kFractureAxisUnknown, kFractureAxisUnknown, kFractureAxisUnknown};

    static std::array<float, kPostDriverCount> MakeUnpinned()
    {
        std::array<float, kPostDriverCount> p{};
        p.fill(std::numeric_limits<float>::quiet_NaN());
        return p;
    }
};

// --sequence: what is written per frame: the display picture (PostCommandLine::picture), the
// input EXR carried through, or both.
enum class SequenceFormat { Picture, Exr, Both };

struct PostCommandLine
{
    std::string         inPath, outPath;   // files, or directories with --sequence
    PostProcessSettings settings;          // the --effects file, then every flag over it
    std::string         pngPath;           // --png: the 8-bit legacy picture (with --gamma)
    std::string         picturePath;       // --picture
    // Resolved for a single frame: the EXR copy-through (an output not ending in a picture
    // extension) and the display picture (a picture output, --picture, or beside the EXR with
    // --format); "" = not written.
    std::string         exrOut, pictureOut;
    // The display picture: format (from pictureOut's extension, or --format), --colorspace,
    // --paper-white, --peak. The grade runs at gamma 1 for it (the colour space encodes)
    // unless --gamma is given, and rolls off to peak / paper white for the HDR spaces.
    image::PictureOptions picture;
    bool                gpu = false;       // --gpu
    bool                fovGiven = false;  // --vignette-fov given (else read from the EXR header)
    std::string         motionPrev;        // --motion-prev
    std::string         driversPath, driverArtPath, writeDrivers;
    bool                printResolved = false;
    // --sequence
    bool                sequence = false;
    SequenceFormat      format = SequenceFormat::Picture;
    int                 first = 0, last = -1, jobs = 1;
    bool                noMotion = false;
    PostMetaStress      meta;
};

// The program should exit right away: --help or a bad command line (code 1).
struct PostCommandLineExit
{
    int         code = 0;
    std::string out;   // stdout
    std::string err;   // stderr
};

using PostCommandLineResult = std::variant<PostCommandLine, PostCommandLineExit>;

// Reads an --effects file into the settings; returns an error message, empty on success.
using PostEffectsLoader = std::function<std::string(const std::string& path, PostProcessSettings& s)>;

// Parses argv (args[0] is the program name). The --effects file is applied first,
// wherever it stands, and every other flag overrides it. Never prints, never exits.
PostCommandLineResult ParsePostArgs(std::span<const char* const> args, const PostEffectsLoader& loadEffects);

} // namespace bhr::post
