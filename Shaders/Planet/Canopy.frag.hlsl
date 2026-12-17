[[vk::binding(0,0)]] StructuredBuffer<float> masks;
float main([[vk::location(0)]] float4 data : TEXCOORD0) : SV_Target0
{
    if (data.w >= 0)
    {
        uint2 cell = min(uint2((data.xy+1)*16),31u);
        if (masks[uint(data.w+0.5)*1024+cell.y*32+cell.x]==0) discard;
    }
    return data.z;
}
