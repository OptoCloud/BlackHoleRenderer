float main(float4 pixel : SV_Position, [[vk::location(0)]] float4 sphere : TEXCOORD0) : SV_Target0
{
    float2 d = pixel.xy - 0.5 - sphere.xy;
    float h = sphere.w * sphere.w - dot(d,d);
    if (h <= 0) discard;
    return sphere.z + sqrt(h) / 1500;
}
