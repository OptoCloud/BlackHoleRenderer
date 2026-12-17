// FlatSpace/StarfieldNear.hlsli - the generated stars near the camera, read from the buffer
// Universe/NearStars.h writes (by device address), added into the ray's sum. Included by
// Starfield.hlsli after the star kernel; not a standalone header.
#ifndef FLATSPACE_STARFIELD_NEAR_HLSLI
#define FLATSPACE_STARFIELD_NEAR_HLSLI

// Those in this ray's bin and the bins within its footprint (3 x 3 samples a footprint apart,
// each bin visited once). tauV = the dust march's optical depths, logRatio its log step.
void SfAddNearStars(inout float3 sum, float3 dir, SfKernel K, float4 nearStars, float4 nearShift,
                    float logRatio, float tauV[SF_MARCH + 1], float shift)
{
    if (!(nearStars.x > 0.0))
        return;

    {
        int    nb    = int(nearStars.y);
        uint64_t base = (uint64_t(asuint(nearStars.w)) << 32) | uint64_t(asuint(nearStars.z));
        uint64_t starBase = base + uint64_t(((uint(6 * nb * nb + 2) + 3u) / 4u) * 16u);
        // nearShift.w: the most a star's direction can have drifted from its bin since the build (rad); the
        // bins the ray reads widen by it so a star that crossed its bin's edge is still found.
        float  pad   = min(K.cull + 0.001, 0.03) + nearShift.w;
        float3 e1    = normalize(cross(dir, abs(dir.z) < 0.9 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0)));
        float3 e2    = cross(dir, e1);
        uint   seen[10];
        int    nseen = 0;
        // The nine neighbour bins, then the list of close stars (bin 6 nb^2), which every ray walks.
        [loop] for (int bk = 0; bk < 10; ++bk)
        {
            int bi = bk % 3 - 1, bj = (bk / 3) % 3 - 1;
            uint bin = bk == 9 ? uint(6 * nb * nb)
                               : NearStarBin(normalize(dir + pad * (float(bi) * e1 + float(bj) * e2)), nb);
            bool dup = false;
            for (int q = 0; q < nseen; ++q) dup = dup || (seen[q] == bin);
            if (dup) continue;
            seen[nseen++] = bin;

            uint s0 = vk::RawBufferLoad<uint>(base + uint64_t(bin) * 4ull, 4);
            uint s1 = vk::RawBufferLoad<uint>(base + uint64_t(bin) * 4ull + 4ull, 4);
            [loop] for (uint si = s0; si < s1; ++si)
            {
                float4 A = vk::RawBufferLoad<float4>(starBase + uint64_t(si) * 32ull, 16);
                float3 v = A.xyz - nearShift.xyz;     // stored from where the stars were built; the observer has moved on
                float  t = dot(v, dir);
                if (t <= 0.0) continue;
                float  d = length(v);
                if (d > nearStars.x) continue;    // the build covers a margin past the radius; the hashed stars own it
                float3 w = v - t * dir;
                float  theta = atan2(length(w), t);
                float  Tk = vk::RawBufferLoad<float>(starBase + uint64_t(si) * 32ull + 16ull, 4);
                float  R  = SfRadiusPc(A.w, Tk);
                float  angR = R / d;
                if (theta > K.cull + 2.5 * angR) continue;

                float fi  = clamp(log(max(d, SF_D0) / SF_D0) / logRatio, 0.0, float(SF_MARCH));
                int   i0  = min(int(fi), SF_MARCH - 1);
                float tau = lerp(tauV[i0], tauV[i0 + 1], fi - float(i0));
                float3 B  = SfDiscRadiance(Tk * shift) * exp(-tau * float3(0.75, 1.0, 1.32));
                SfAddStar(K, sum, w / d, theta, angR, B);
            }
        }
    }
}

#endif // FLATSPACE_STARFIELD_NEAR_HLSLI
