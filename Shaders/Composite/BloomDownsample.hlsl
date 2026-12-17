// Composite/BloomDownsample.hlsl - bright-pass + first 2x downsample (bloom level 0).
//
// Reads the full-res HDR image, applies a soft-knee bright-pass, and produces the
// first 1/2-resolution bloom level using a 5-group 13-tap box filter with Karis
// average weights to suppress fireflies from isolated bright pixels.

struct Push
{
    uint  dstW, dstH;   // 1/2-res (output) dimensions
    uint  srcW, srcH;   // full-res (input) dimensions
    float exposure;
    float threshold;
    float knee;         // soft-knee half-width
    float pad;
};
[[vk::push_constant]] Push pc;

[[vk::binding(0, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Src;
[[vk::binding(1, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Dst;

float3 LoadSrc(int2 p)
{
    int2 lim = int2(pc.srcW - 1, pc.srcH - 1);
    return g_Src[clamp(p, int2(0, 0), lim)].rgb * pc.exposure;
}

// Manual bilinear: sample g_Src at fractional position pos (in src pixel space).
float3 BilinearSrc(float2 pos)
{
    int2   i0 = int2(floor(pos));
    float2 f  = pos - float2(i0);
    int2   lim = int2(pc.srcW - 1, pc.srcH - 1);
    float3 p00 = g_Src[clamp(i0,            int2(0,0), lim)].rgb * pc.exposure;
    float3 p10 = g_Src[clamp(i0+int2(1,0), int2(0,0), lim)].rgb * pc.exposure;
    float3 p01 = g_Src[clamp(i0+int2(0,1), int2(0,0), lim)].rgb * pc.exposure;
    float3 p11 = g_Src[clamp(i0+int2(1,1), int2(0,0), lim)].rgb * pc.exposure;
    return lerp(lerp(p00, p10, f.x), lerp(p01, p11, f.x), f.y);
}

// Soft-knee bright-pass: returns the HDR portion of c above the threshold.
float3 BrightPass(float3 c)
{
    float lum = dot(c, float3(0.2126, 0.7152, 0.0722));
    float lo = pc.threshold - pc.knee;
    float hi = pc.threshold + pc.knee;
    float t;
    if (lum < lo)
        t = 0.0;
    else if (lum > hi || pc.knee < 1e-5)
        t = (lum - pc.threshold) / max(lum, 1e-6);
    else
    {
        float x = lum - lo;
        t = x * x / (4.0 * pc.knee * max(lum, 1e-6));
    }
    return c * saturate(t);
}

// Karis average weight: downweight bright samples to suppress fireflies.
float KarisWeight(float3 c)
{
    float lum = dot(c, float3(0.2126, 0.7152, 0.0722));
    return 1.0 / (1.0 + lum);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.dstW || id.y >= pc.dstH)
        return;

    // Output pixel centre in source texel coordinates (each dst pixel = 2x2 src pixels;
    // BilinearSrc reads integer positions as texel centres, so the block's centre is + 0.5
    // and every tap averages a 2x2 block, as in Post/PostBloom.hlsli).
    float2 sc = float2(id.xy) * 2.0 + 0.5;

    // 5-group 13-tap box (Jimenez 2014): 4 diagonal bilinear quads + 1 centre quad.
    float3 A = BilinearSrc(sc + float2(-1, -1));
    float3 B = BilinearSrc(sc + float2(+1, -1));
    float3 C = BilinearSrc(sc + float2(-1, +1));
    float3 D = BilinearSrc(sc + float2(+1, +1));
    float3 E = BilinearSrc(sc);

    // Bright-pass every group.
    A = BrightPass(A); float wA = KarisWeight(A);
    B = BrightPass(B); float wB = KarisWeight(B);
    C = BrightPass(C); float wC = KarisWeight(C);
    D = BrightPass(D); float wD = KarisWeight(D);
    E = BrightPass(E); float wE = KarisWeight(E);

    // Corners weighted 0.125 each (sum 0.5), centre weighted 0.5.
    // Normalise after Karis weighting.
    float3 result = (A*wA + B*wB + C*wC + D*wD) * 0.125 + E*wE * 0.5;
    float  wTotal = (wA   + wB   + wC   + wD  ) * 0.125 + wE   * 0.5;
    result /= max(wTotal, 1e-6);

    g_Dst[id.xy] = float4(result, 1.0);
}
