// Post/PostShared.hlsli - every per-pixel post-process effect, ONCE, compiled by both C++
// (included inside namespace bhr::post; the CPU backend runs it on a thread pool) and DXC
// (the GPU post chain, Shaders/Post/*.hlsl). Written in the common subset described in
// PostCompat.hlsli. This file only gathers the parts, one header per effect; a GPU entry
// shader includes Post/PostGpu.hlsli and the parts it runs, not this file. The physics and
// the look of each effect are documented where the code is; the host-side settings,
// per-frame builders and lens precomputes live in Source/PostProcessCore (C++ only).
//
// Every function takes PostParams (flat scalars built once per frame from
// PostProcessSettings by MakePostParams) instead of the settings struct, so the same
// bytes can be uploaded to the GPU. Pure ASCII.

#ifndef POST_SHARED_HLSLI
#define POST_SHARED_HLSLI

#include "Post/PostCompat.hlsli"
#include "Post/PostConstants.hlsli"     // enumerations, flare constants
#include "Post/PostCommon.hlsli"        // FlareEmitter, FlareGhost, PostParams
#include "Post/PostTonemap.hlsli"
#include "Post/PostBloom.hlsli"
#include "Post/PostFlare.hlsli"
#include "Post/PostFrameTypes.hlsli"    // SensorUpset, LinkFrame, CamOptics, CamFrame
#include "Post/PostStress.hlsli"        // hashes, classic and physical styles
#include "Post/PostComposite.hlsli"
#include "Post/PostCamera.hlsli"        // camera style
#include "Post/PostGrain.hlsli"
#include "Post/PostFftSources.hlsli"
#include "Post/PostVhs.hlsli"           // VhsFrame, record and playback stages

#endif // POST_SHARED_HLSLI
