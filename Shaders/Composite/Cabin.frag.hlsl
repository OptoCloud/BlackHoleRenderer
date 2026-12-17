struct Push { float4 eye; float4 controls; float4 light; };
[[vk::push_constant]] Push pc;

float4 main(float4 pixel : SV_Position, float3 p : TEXCOORD0,
            float3 normal : TEXCOORD1, nointerpolation float4 paint : TEXCOORD2) : SV_Target
{
    float3 n = normalize(normal);
    float3 eye = normalize(pc.eye.xyz-p);
    if (dot(n,eye)<0) n = -n;
    float3 key = normalize(pc.light.xyz);
    float3 lamp = float3(-370,-210,339)-p;
    float falloff = 137000 / (25000+dot(lamp,lamp));
    float3 warm = float3(1,.61,.32);
    float3 cool = float3(.56,.74,1);
    float3 l = normalize(lamp);
    float3 base = paint.rgb;
    float metal = paint.w == 1 ? 1 : .0;
    float3 diffuse = float3(.14,.15,.17) + cool*(.25+.56*saturate(dot(n,key))) +
                     warm*falloff*saturate(dot(n,l));
    float gloss = lerp(18,64,metal);
    float3 shine = cool*pow(saturate(dot(n,normalize(key+eye))),gloss)
                 + warm*falloff*pow(saturate(dot(n,normalize(l+eye))),gloss);
    float3 lit = base*diffuse + (.019+.23*metal)*shine;
    float grain = frac(52.982*frac(dot(floor(pixel.xy),float2(.06711,.005837))));
    // Soft contact around the dial housings and console recesses.
    float2 panel = p.xy*800/p.z;
    float radial = length(float2(abs(panel.x)-252,panel.y-335));
    float shadow = smoothstep(100,134,radial);
    float2 aperture = abs(panel-float2(0,328))-float2(110,74);
    float hood = smoothstep(0,38,max(aperture.x,aperture.y));
    if (p.z>746) lit *= .32+.68*min(shadow,hood);
    lit *= 1-.48*smoothstep(735,810,p.z)*smoothstep(155,255,panel.y);
    lit *= .87+.26*grain;
    if (paint.w == 2 || paint.w == 4 || paint.w == 5) lit = base;
    if (paint.w == 3 && pc.eye.w>=0)
    {
        float wave = 1-abs(1-pc.eye.w);
        float strip = saturate(1-abs(frac(p.y/110+wave*2)-.5)*6);
        lit += (pc.eye.w<1 ? float3(.06,.64,1) : float3(1,.28,.03))*strip*pc.controls.w;
    }
    return float4(lit,1);
}
