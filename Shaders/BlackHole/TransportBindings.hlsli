// Full-frame targets and inputs shared by TileTransport and AnalyticShadow.
// Keep PushTile local to each entry point (see docs/Shader-Conventions.md).
#ifndef BLACKHOLE_TRANSPORT_BINDINGS_HLSLI
#define BLACKHOLE_TRANSPORT_BINDINGS_HLSLI

// set 0: camera + full-frame outputs (classification is done inline now)
[[vk::binding(0, 0)]] ConstantBuffer<CameraData>                         camera;
[[vk::binding(1, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_HdrColor;
[[vk::binding(2, 0)]] [[vk::image_format("r32ui")]]   RWTexture2D<uint>   g_HitMask;
[[vk::binding(3, 0)]] [[vk::image_format("r32ui")]]   RWTexture2D<uint>   g_StepCount;
[[vk::binding(4, 0)]] [[vk::image_format("r32f")]]    RWTexture2D<float>  g_ClosestR;
[[vk::binding(5, 0)]] [[vk::image_format("r32ui")]]   RWTexture2D<uint>   g_SsaaCount;
[[vk::binding(6, 0)]] [[vk::image_format("rgba32f")]] RWTexture2D<float4> g_EscapeDir;

// set 1: black hole UBO
[[vk::binding(0, 1)]] ConstantBuffer<GpuBlackHole>                       bh;

// set 2: sky cubemap
[[vk::binding(0, 2)]] TextureCube<float4>                                SkyCubemap;
[[vk::binding(0, 2)]] SamplerState                                       SkySampler;

#endif // BLACKHOLE_TRANSPORT_BINDINGS_HLSLI
