// Post/PostGpu.hlsli - what the GPU post chain (Source/PostProcessGpu/GpuPostChain) and its
// entry shaders (Shaders/Post/Post*.hlsl) share: the per-frame block the host uploads (also
// compiled by C++, so the layout is typed once), and in HLSL the one binding table every
// post shader declares from. A shader uses some of the bindings; DXC strips the rest and the
// host writes only the bindings the reflected layout still has. It holds the types only: each
// entry shader includes the effect headers it runs (Post/PostBloom.hlsli, ...), so an edit to
// one effect rebuilds only the shaders that use it. Pure ASCII.

#ifndef POST_GPU_HLSLI
#define POST_GPU_HLSLI

#include "Post/PostFrameTypes.hlsli"
#include "Post/PostVhsFrame.hlsli"

PP_CONST int kPostFftMaxN = 4096;   // longest FFT line (groupshared: 32 KB of float2)
PP_CONST int kCrackBinsGpu = 8;     // LensCrack.h kCrackBins (static_assert in GpuPostChain.cpp)

// Uploaded once per Record (vkCmdUpdateBuffer, < 64 KB). Scalars and float2 only, so C++
// and the DX structured-buffer layout agree; Vulkan's storage-buffer rules also want every
// float2 at a multiple of 8 and the size a multiple of 8 (CamOptics holds one), hence pad0.
// GpuPostChain.cpp asserts the size and offsets.
struct PostFrameGpu
{
    PostParams  p;
    SensorUpset up;
    uint        pad0;   // CamOptics (float2 axis) at a multiple of 8
    CamOptics   o;
    CamFrame    cf;
    LinkFrame   lf;
    int   w;            // active extent
    int   h;
    int   mipW;         // bloom level 0 (half resolution) = flare layer size
    int   mipH;
    int   psfDim;
    uint  hasPsf;
    int   numEmitters;
    int   numGhosts;
    int   crackQw;      // crack field grid
    int   crackQh;
    int   crackStep;
    int   crackFrags;   // 0 = no crack
    float smearA;       // blooming spill recursion factor exp(-1 / bloomLen)
    float smearK;       // and its normalisation 0.5 (1 - a) / a
    uint  cameraComposite;  // Camera style composite (cf), else the normal one (up)
    uint  classicFailure;   // Classic readout failure after the grain
    float invE;         // 1 / exposure (radiation hits into the pre-exposure bloom source)
    float lensInvN;     // 1 / (nx ny) of the lens-bloom FFT grid
    int   lensNx;
    int   lensNy;
};

#if !defined(__cplusplus)

// Push constants every post shader shares (meaning per pass, see GpuPostChain.cpp).
struct PostPush
{
    int  srcW;
    int  srcH;
    int  dstW;
    int  dstH;
    uint n;             // FFT: line length; MAC: element count
    uint logN;
    uint elemStride;
    uint lineStride;
    uint chanStride;
    int  sign;          // -1 forward, +1 inverse
    uint pad0;
    uint pad1;
};
[[vk::push_constant]] PostPush pc;

// ---- set 0: the binding table ------------------------------------------------
[[vk::binding(0, 0)]]  [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Src;     // generic source (pass variant)
[[vk::binding(1, 0)]]  [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Dst;     // generic destination (pass variant)
[[vk::binding(2, 0)]]  [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Input;   // the HDR being graded
[[vk::binding(3, 0)]]  [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Bloom0;  // bloom level 0 (half res)
[[vk::binding(4, 0)]]  [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Flare;   // flare layer (half res)
[[vk::binding(5, 0)]]  [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Smear;   // blooming spill (camera style)
[[vk::binding(6, 0)]]  [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_Psf;     // diffraction PSF
[[vk::binding(7, 0)]]  StructuredBuffer<PostFrameGpu>    g_Frame;
[[vk::binding(8, 0)]]  StructuredBuffer<FlareEmitter>    g_Emitters;
[[vk::binding(9, 0)]]  StructuredBuffer<FlareGhost>      g_Ghosts;
[[vk::binding(10, 0)]] StructuredBuffer<float>           g_CrackWeight;
[[vk::binding(11, 0)]] StructuredBuffer<float>           g_CrackScatter;
[[vk::binding(12, 0)]] StructuredBuffer<float2>          g_CrackShift;
[[vk::binding(13, 0)]] RWStructuredBuffer<float2>        g_Fft;       // the grid a pass works on (variant)
[[vk::binding(15, 0)]] StructuredBuffer<float2>          g_FftKernel; // kernel spectra
[[vk::binding(16, 0)]] StructuredBuffer<float2>          g_Twiddle;   // exp(-2 pi i j / kPostFftMaxN), j < N/2
[[vk::binding(17, 0)]] RWStructuredBuffer<float4>        g_Scratch;   // float work buffer (blooming spill)
[[vk::binding(18, 0)]] RWStructuredBuffer<float>         g_VhsWork;   // VHS planes and per-row arrays
[[vk::binding(19, 0)]] StructuredBuffer<VhsFrame>        g_Vhs;       // VHS per-frame block

// float -> half bits, round to nearest even, overflow to inf, subnormals flushed: the CPU
// backend's FloatToHalfBits (Utils/Half.h). Storage-image stores and f32tof16 round in an
// implementation-defined way (toward zero on some GPUs, a systematic half-ulp bias), so
// every store goes through this and writes a value the format holds exactly.
uint FloatToHalfBitsRte(float f)
{
    const uint bits = asuint(f);
    const uint sign = (bits >> 16) & 0x8000u;
    const int  e    = int((bits >> 23) & 0xFFu) - 127 + 15;
    const uint man  = bits & 0x7FFFFFu;
    if (((bits >> 23) & 0xFFu) == 0xFFu) return sign | 0x7C00u | (man != 0u ? 0x200u : 0u);
    if (e >= 0x1F) return sign | 0x7C00u;
    if (e <= 0) return sign;
    uint m = man >> 13;
    const uint rem = man & 0x1FFFu;
    if (rem > 0x1000u || (rem == 0x1000u && (m & 1u) != 0u))
    {
        ++m;
        if (m == 0x400u) return sign | (uint(e + 1) << 10);
    }
    return sign | (uint(e) << 10) | m;
}
float  RoundHalf(float v)  { return f16tof32(FloatToHalfBitsRte(v)); }
float3 RoundHalf(float3 v) { return float3(RoundHalf(v.x), RoundHalf(v.y), RoundHalf(v.z)); }
// What a Half4 store keeps, as an image texel.
float4 Half4Texel(float3 v, float a) { return float4(RoundHalf(v), RoundHalf(a)); }

#endif

#endif // POST_GPU_HLSLI
