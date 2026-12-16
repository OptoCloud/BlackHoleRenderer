// Post/PostConstants.hlsli - the enumerations and the lens flare constants (the C++ settings
// in PostSettings.h use them as well).
// Part of the shared post-process source (PostShared.hlsli includes every part), compiled
// by C++ and DXC; rules in PostCompat.hlsli. Pure ASCII.

#ifndef POST_CONSTANTS_HLSLI
#define POST_CONSTANTS_HLSLI

#include "Post/PostCompat.hlsli"

// --------------------------------------------------------------------------
// Enumerations (the values of the C++ enum classes in PostProcessSettings).
// --------------------------------------------------------------------------
PP_CONST uint kTonemapNone     = 0u;
PP_CONST uint kTonemapReinhard = 1u;
PP_CONST uint kTonemapACES     = 2u;
PP_CONST uint kTonemapAgX      = 3u;
PP_CONST uint kBloomPyramid    = 0u;
PP_CONST uint kBloomLens       = 1u;
PP_CONST uint kGhostPoints     = 0u;
PP_CONST uint kGhostImage      = 1u;
PP_CONST uint kGlitchClassic   = 0u;
PP_CONST uint kGlitchPhysical  = 1u;
PP_CONST uint kGlitchCamera    = 2u;

// --------------------------------------------------------------------------
// Lens flare constants (see the flare block in PostProcessCore.h for the energy model).
// --------------------------------------------------------------------------
PP_CONST int   kFlarePsfDim      = 512;  // square RGB diffraction PSF
PP_CONST int   kMaxFlareGhosts   = 64;   // ghost-table capacity
PP_CONST int   kMaxFlareEmitters = 48;   // auto + explicit emitters per frame
PP_CONST int   kMaxFlareLights   = 8;    // explicit point lights in settings

PP_CONST float kFlarePsfStoreScale   = 1.0e6f;
PP_CONST float kFlarePointLightArea  = 4.0e-5f;
PP_CONST float kFlareDiffractionGain = 14.0f;
PP_CONST float kFlareGhostGain       = 0.9f;
PP_CONST float kFlareStreakGain      = 0.02f;
PP_CONST float kLensBloomDiffractionGain = 1.0f;
PP_CONST float kImageGhostGain = 0.02f;

#endif // POST_CONSTANTS_HLSLI
