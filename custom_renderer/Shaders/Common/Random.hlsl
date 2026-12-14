// Common/Random.hlsl - low-discrepancy and hash utilities.
//
// A cheap per-pixel hash for the progressive preview's density test (GenerateSamples).

#ifndef COMMON_RANDOM_HLSL
#define COMMON_RANDOM_HLSL

// Interleaved gradient noise - high-frequency, deterministic, cheap.
// Used for the per-pixel density test.
float InterleavedGradientNoise(uint2 p, uint frame)
{
    // Cycle the frame index through a small set to avoid correlating with
    // the Halton sequence.
    float2 pp = float2(p) + float(frame) * float2(47.0, 17.0);
    return frac(52.9829189 * frac(0.06711056 * pp.x + 0.00583715 * pp.y));
}

#endif // COMMON_RANDOM_HLSL
