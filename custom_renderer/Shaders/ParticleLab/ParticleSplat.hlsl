// ParticleLab/ParticleSplat.hlsl - additive Gaussian splat, one thread per
// particle (and per ring sample). Projects with the column-major VP in the push
// constant, then accumulates a small Gaussian into the HDR target. The additive
// read-modify-write is intentionally non-atomic: overlapping splats can race and
// drop a contribution, exactly as FlatSpace/StarGen.hlsl does - visually it reads
// as glow and is cheap. Upgrade path if it ever matters: accumulate into an
// R32_UINT fixed-point buffer with InterlockedAdd, then resolve in the tonemap.

#include "ParticleLab/ParticleCommon.hlsli"

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint i = id.x;
    uint count = (uint)pc.misc2.y;
    if (i >= count) return;

    float4 p     = Particles[i];
    float3 world = p.xyz;
    float  tag   = p.w;

    float3 proj = ProjectPoint(world);
    if (proj.z < 0.0) return;
    float cx = proj.x, cy = proj.y;

    // Decode by the .w tag: rings are negative sentinels, particles are >= 0.
    float3 col;
    float  radius;
    if (tag < -1.5)                  // outer ring
    {
        col    = float3(0.3, 0.2, 0.15);
        radius = 1.0;
    }
    else if (tag < -0.5)             // inner ring
    {
        col    = float3(0.5, 0.6, 0.8);
        radius = 1.0;
    }
    else                             // particle
    {
        // Unpack (see ParticleCommon.hlsli): h fraction in the integer part, u in the fraction.
        float k    = floor(tag);
        float u    = (tag - k) * pc.misc3.w;
        uint  mode = (uint)(pc.misc3.y + 0.5);
        bool  gas  = mode >= 2u;
        bool  temp = (mode & 1u) != 0u;
        col = temp ? ColorByTemp(u) : ColorByRadius(length(world));

        if (!gas)
        {
            radius = pc.view.z;      // pointRadius: a crisp dot
        }
        else
        {
            // GAS: draw the particle as what it IS in SPH - a smooth blob of matter of
            // radius ~h - instead of a dot. World size = blobScale * h_i; on-screen size
            // from projecting it (the largest of three axis offsets, so it works from
            // any view angle). Overlapping blobs add up to a column-density image:
            // dense regions glow, sparse ones fade, filaments and eddies become visible.
            float hWorld = pc.view.z * ((k > 0.5) ? (k - 1.0) / 253.0 : 0.35);
            hWorld = max(hWorld, 1e-3);
            float3 px = ProjectPoint(world + float3(hWorld, 0, 0));
            float3 py = ProjectPoint(world + float3(0, hWorld, 0));
            float3 pz = ProjectPoint(world + float3(0, 0, hWorld));
            float rpx = 0.0;
            if (px.z > 0.0) rpx = max(rpx, length(px.xy - proj.xy));
            if (py.z > 0.0) rpx = max(rpx, length(py.xy - proj.xy));
            if (pz.z > 0.0) rpx = max(rpx, length(pz.xy - proj.xy));
            float sigmaGas = clamp(rpx, 0.6, 22.0);     // cap: cost and additive-race control
            // Same MASS per particle whatever its size: peak ~ 1/sigma^2. A big diffuse
            // blob is faint, a small dense one bright - without this, resolution (small h)
            // would make the inner disk look emptier instead of denser.
            col   *= 2.2 / (sigmaGas * sigmaGas + 1.2);
            // A particle pinned at the MAXIMUM smoothing length has found no neighbours:
            // it is a lone stray, not part of the fluid, and thousands of them drawing
            // maximum-size blobs fog the whole frame. Fade them out.
            float hRel = (k > 0.5) ? (k - 1.0) / 253.0 : 0.35;
            col *= 1.0 - 0.92 * smoothstep(0.80, 0.98, hRel);
            radius = sigmaGas * 2.6;                     // loop extent; sigma = radius * 0.5 below is overridden
            float inv = 1.0 / (2.0 * sigmaGas * sigmaGas);
            uint gw = (uint)pc.view.x, gh = (uint)pc.view.y;
            int gx0 = max(0, (int)floor(cx - radius)), gx1 = min((int)gw - 1, (int)ceil(cx + radius));
            int gy0 = max(0, (int)floor(cy - radius)), gy1 = min((int)gh - 1, (int)ceil(cy + radius));
            for (int yy = gy0; yy <= gy1; ++yy)
                for (int xx = gx0; xx <= gx1; ++xx)
                {
                    float ddx = xx - cx, ddy = yy - cy;
                    float gg = exp(-(ddx * ddx + ddy * ddy) * inv);
                    if (gg > 0.02)
                    {
                        float4 cur = Target[uint2(xx, yy)];
                        Target[uint2(xx, yy)] = float4(cur.rgb + col * gg, cur.a);
                    }
                }
            return;
        }
    }

    float sigma   = max(0.4, radius * 0.5);
    float inv2s2  = 1.0 / (2.0 * sigma * sigma);

    uint w = (uint)pc.view.x, h = (uint)pc.view.y;
    int x0 = max(0, (int)floor(cx - radius)), x1 = min((int)w - 1, (int)ceil(cx + radius));
    int y0 = max(0, (int)floor(cy - radius)), y1 = min((int)h - 1, (int)ceil(cy + radius));

    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x)
        {
            float dx = x - cx, dy = y - cy;
            float g = exp(-(dx * dx + dy * dy) * inv2s2);
            if (g > 0.01)
            {
                float4 cur = Target[uint2(x, y)];
                Target[uint2(x, y)] = float4(cur.rgb + col * g, cur.a);
            }
        }
}
