float4 main([[vk::location(0)]] float4 paint : COLOR0,
            [[vk::location(1)]] float3 uv : TEXCOORD0) : SV_Target0
{
    float shade;
    if (paint.w < 0.5)
    {
        // Longitudinal bark furrows, attenuated below a pixel.
        float theta = uv.x*6.2831853;
        float ridge = theta*17 + uv.z + 1.4*sin(theta*4+uv.y*2.8);
        float weight = 1-smoothstep(0.8,3.14,fwidth(ridge));
        shade = 1 + weight*(0.21*sin(ridge)+0.12*sin(2*ridge+uv.y));
    }
    else
    {
        float vein = 1-smoothstep(0.02,0.10,abs(uv.y));
        shade = 0.76 + 0.32*uv.x + 0.14*vein + 0.12*uv.y;
    }
    return float4(paint.rgb*shade,-1);
}
