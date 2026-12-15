#pragma once

// PostProcessCore/PostSettingsJson.h - PostProcessSettings <-> JSON, one writer and one
// reader for every file that stores a grade: user/settings.json ("post"), scenario files
// ("livePost") and anything else that keeps a post setup. Key names are part of those file
// formats: never rename one, only add.
//
// Backward compatibility: the legacy realtime-only settings older app versions stored (VRPostFX:
// "bloom", "grain", "tonemap" as an int, "bloomIntensity" for a bright-pass pyramid) still
// load. A file without "bloomMode" that has the old "bloom" key was written by the old
// realtime chain, so it gets the pyramid bloom it was tuned for.
//
// Per-frame values (frameIndex, the rolling-shutter rotation, the camera-failure strengths and
// their history, crackCount) are not stored; they come from the frame being graded (the
// drivers, PostEffects.h). The effect system's responses and events are stored as
// "fxResponse" and "events" objects (PostEffectTypes.h names).

#include "PostProcessCore/PostProcessCore.h"

#include <nlohmann/json_fwd.hpp>

namespace bhr::post {

nlohmann::json PostSettingsToJson(const PostProcessSettings& s);

// Missing or wrongly typed keys keep the value `s` already has; numbers are clamped to the
// slider ranges where an out-of-range value would break the grade.
void PostSettingsFromJson(const nlohmann::json& j, PostProcessSettings& s);

} // namespace bhr::post
