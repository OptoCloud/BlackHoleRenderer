// Camera space in km, reversed depth with an infinite far plane.
float4 main([[vk::location(0)]] float3 camera : POSITION,
            [[vk::location(1)]] float4 material : COLOR0,
            [[vk::location(0)]] out float4 paint : COLOR0) : SV_Position
{
    paint = material;
    return float4(camera.xy, 0.00001, camera.z);
}
