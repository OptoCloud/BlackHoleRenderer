#ifndef POST_FFT_MATH_HLSLI
#define POST_FFT_MATH_HLSLI

// Both the butterfly and the spectrum product store (real, imaginary).
float2 FftMultiply(float2 a, float2 b)
{
    return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x);
}

#endif
