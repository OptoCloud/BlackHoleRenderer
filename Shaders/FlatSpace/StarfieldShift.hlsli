// Included after SfRadiusPc. The radius is intrinsic. Only the spectrum shifts.
float3 SfBandFlux(float L, float T, float shift)
{
    float R = SfRadiusPc(L, T);
    return SfDiscRadiance(T * shift) * (R * R);
}

// Same population as kSfJ and kSfA. Integrate the main sequence with two Gauss
// nodes in log luminosity (variance of the 256 equally spaced samples). Giants
// have fixed temperature, so their flux scales exactly with luminosity.
void SfBandLight(int k, float shift, out float3 J, out float A)
{
    if (shift == 1.0)
    {
        J = kSfJ[k];
        A = kSfA[k];
        return;
    }
    float L = kSfL[k], T = kSfT[k];
    float node = sqrt(257.0 / (3.0 * 255.0));
    float3 mean = 0.5 * (SfBandFlux(L * exp2(-node), T * exp2(-0.12 * node), shift)
                       + SfBandFlux(L * exp2( node), T * exp2( 0.12 * node), shift));
    float3 peak = SfBandFlux(2.0 * L, T * exp2(0.12), shift);
    if (kSfGiant[k] > 0.0)
    {
        float3 giant = SfBandFlux(2.0 * L, kSfGiantT[k], shift);
        // Mean L / max L from the geometric series 2^(2 i / 255 - 2).
        float fraction = ceil(256.0 * kSfGiant[k]) / 256.0;
        mean = lerp(mean, giant * 0.5413400510268341, fraction);
        peak = max(peak, giant);
    }
    J = 0.8 * 3.14159265 * mean;
    A = sqrt(0.4 * max(peak.x, max(peak.y, peak.z)));
}
