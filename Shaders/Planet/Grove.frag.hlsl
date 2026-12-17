struct Params { float4 screen; float4 sun; };
[[vk::push_constant]] Params pc;
[[vk::binding(0,0)]] StructuredBuffer<float> masks;
float4 main(float4 pixel : SV_Position, [[vk::location(0)]] float4 paint : COLOR0,
            [[vk::location(1)]] float4 box : TEXCOORD0, [[vk::location(2)]] float4 data : TEXCOORD1,
            out float depth : SV_Depth) : SV_Target0
{
    depth = pixel.z;
    if (data.w < 0) return float4(paint.rgb,-1);
    float2 uv = (pixel.xy - box.xy) * float2(1,-1) / box.zw;
    float r2 = dot(uv,uv);
    if (r2 >= 1) discard;
    float leaf = 1;
    if (box.z >= 1.35)
    {
        uint2 cell = min(uint2((uv + 1) * 16),31u);
        leaf = masks[uint(data.z) * 1024 + cell.y * 32 + cell.x];
        if (leaf == 0) discard;
    }
    float front = sqrt(1-r2);
    depth = 0.00001 / max(0.0001, data.x - data.y * front * 0.6);
    float diffuse = max(0,dot(pc.sun.xyz,float3(uv,-front)));
    return float4(paint.rgb * leaf * (0.51 + 0.61 * diffuse + 0.28 * max(0,pc.sun.z)), -1);
}
