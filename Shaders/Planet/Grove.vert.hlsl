// Per-instance records describe either a screen-facing shoot or a stem.
struct Params { float4 screen; float4 sun; };
[[vk::push_constant]] Params pc;

float4 main(uint id : SV_VertexID, [[vk::location(0)]] float4 a : POSITION,
            [[vk::location(1)]] float4 b : TEXCOORD0, [[vk::location(2)]] float4 tint : COLOR0,
            [[vk::location(0)]] out float4 paint : COLOR0,
            [[vk::location(1)]] out float4 box : TEXCOORD0,
            [[vk::location(2)]] out float4 data : TEXCOORD1) : SV_Position
{
    float2 corner = float2(id & 1, id >> 1) * 2 - 1;
    box = a;
    data = b;
    paint = tint;
    if (b.w < 0)
    {
        float3 side = normalize(cross(b.xyz - a.xyz, a.xyz));
        float3 v = (id < 2 ? a.xyz : b.xyz) + side * (corner.x * a.w * (id < 2 ? 1 : 0.74));
        paint.rgb *= 0.79 + corner.x * 0.38 * dot(side, pc.sun.xyz);
        return float4(v.xy * float2(1,-1) * pc.screen.z * pc.screen.xy, 0.00001, v.z);
    }
    // Round the box outward. The fragment test uses the exact ellipse.
    float2 pixel = a.xy + corner * (a.zw + 0.5);
    return float4(pixel * pc.screen.xy - 1, 0.00001 / b.x, 1);
}
