// Resolve after all terrain and grove draws. Depth is near / camera Z.
[[vk::binding(0,0)]] Texture2D<float> cameraDepth;
[[vk::binding(1,0)]] Texture2D<float> crownHeight;
[[vk::binding(2,0)]] RWStructuredBuffer<float4> lighting;
[[vk::binding(3,0)]] Texture2D<float> canopy;
struct Params { float4 screen; float4 sun; float4 lightX; float4 lightY; float4 up; float4 east; float4 eye; float4 weather; };
[[vk::push_constant]] Params pc;

#include "Planet/FlightCloud.hlsli"

[numthreads(8,8,1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint w,h;
    cameraDepth.GetDimensions(w,h);
    if (id.x >= w || id.y >= h) return;
    float depth = cameraDepth.Load(int3(id.xy,0));
    float loss = 0;
    float2 xy = (float2(id.xy) + 0.5 - float2(w,h) * 0.5) * float2(1,-1);
    float3 ray = float3(xy / pc.screen.z,1);
    float range = depth>0 ? length(ray)*(0.00001/depth) : 0;
    if (depth > 0 && pc.screen.w>=0)
    {
        float3 p = ray * (0.00001 / depth);
        float2 uv = float2(dot(p,pc.lightX.xyz),dot(p,pc.lightY.xyz)) * 1500 + 1536;
        if (all(uv > 1) && all(uv < 3070))
        {
            float z = dot(p,pc.sun.xyz);
            [unroll] for (int j=-1;j<=1;++j)
                [unroll] for (int i=-1;i<=1;++i)
                    loss += smoothstep(0.001,0.006,crownHeight.Load(int3(int2(uv)+int2(i,j),0))-z) / 9;
        }
        float2 local = float2(dot(p,pc.lightX.xyz),dot(p,pc.lightY.xyz));
        float fade = 1-smoothstep(0.046,0.062,max(abs(local.x),abs(local.y)));
        if (pc.screen.w>0 && fade>0)
        {
            int2 texel=int2(local*16000+1024);
            float nearLoss=0;
            float z=dot(p,pc.sun.xyz);
            [unroll] for (int j=-1;j<=1;++j)
                [unroll] for (int i=-1;i<=1;++i)
                    nearLoss+=smoothstep(0.00009,0.00038,canopy.Load(int3(texel+int2(i,j),0))-z)/9;
            loss=lerp(loss,nearLoss,fade);
        }
    }
    float3 dir=normalize(ray);
    float3 cloud=Weather(dir,range);
    lighting[id.y*w+id.x] = float4(loss,cloud.x*cloud.z,cloud.y,ColumnKm(dir,range));
}
