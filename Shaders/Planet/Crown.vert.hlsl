float4 main(uint id : SV_VertexID, [[vk::location(0)]] float4 crown : POSITION,
            [[vk::location(0)]] out float4 sphere : TEXCOORD0) : SV_Position
{
    sphere = crown;
    float2 corner = float2(id & 1, id >> 1) * 2 - 1;
    float2 pixel = crown.xy + 0.5 + corner * (crown.w + 0.5);
    return float4(pixel / 1536 - 1,0,1);
}
