// Light-space coordinates in kilometres relative to the eye.
float4 main(uint id : SV_VertexID, [[vk::location(0)]] float4 a : POSITION,
            [[vk::location(1)]] float4 b : TEXCOORD0, [[vk::location(2)]] float4 tint : COLOR0,
            [[vk::location(0)]] out float4 data : TEXCOORD0) : SV_Position
{
    float2 corner = float2(id & 1, id >> 1) * 2 - 1;
    float2 xy;
    if (b.w < 0)
    {
        float2 axis = b.xy - a.xy;
        float2 along = dot(axis,axis)>1e-16 ? normalize(axis) : float2(1,0);
        float3 end = id < 2 ? a.xyz : b.xyz;
        xy = end.xy + a.w*(corner.x*float2(-along.y,along.x)+corner.y*along);
        data = float4(corner,end.z+a.w,-1);
    }
    else
    {
        xy = a.xy + a.w*corner;
        data = float4(corner,a.z,tint.x);
    }
    return float4(xy / 0.064,0,1);
}
