// Object-fixed tapered wood and leafy twigs. All lengths are in km.
struct Params { float4 screen; float4 sun; float4 lightX; float4 lightY; float4 up; float4 east; };
[[vk::push_constant]] Params pc;

float4 main(uint id : SV_VertexID, [[vk::location(0)]] float4 a : POSITION,
            [[vk::location(1)]] float4 b : TEXCOORD0, [[vk::location(2)]] float4 tint : COLOR0,
            [[vk::location(0)]] out float4 paint : COLOR0,
            [[vk::location(1)]] out float3 uv : TEXCOORD0) : SV_Position
{
    float3 delta = b.xyz - a.xyz;
    float3 axis = normalize(delta);
    float3 u = normalize(cross(axis, abs(dot(axis,pc.up.xyz)) < 0.92 ? pc.up.xyz : pc.east.xyz));
    float3 v = cross(axis,u);
    float3 pos;
    if (b.w >= 0)
    {
        // A ring at each joint, with a small overlap at bends.
        float t = id & 1;
        float angle = (id >> 1) * (6.2831853 / 12);
        float3 normal = u*cos(angle) + v*sin(angle);
        float r = lerp(a.w,b.w,t);
        float rib = sin(5*angle+tint.w) + 0.45*sin(9*angle-tint.w);
        pos = a.xyz + t*delta + r*(normal*(1 + 0.054*rib) + axis*(t-0.5)*0.44);
        float direct = saturate(dot(normal,pc.sun.xyz));
        float sky = saturate(0.5+0.5*dot(normal,pc.up.xyz));
        paint = float4(tint.rgb*(0.18 + 0.31*sky + 1.48*direct + 0.28*saturate(dot(normal,pc.east.xyz))),0);
        uv = float3((id >> 1)/12.0,t*length(delta)*1000,tint.w);
    }
    else
    {
        // Eight curved blades. Each twelve-vertex strip starts and ends
        // with a repeated vertex so adjacent leaves have no bridging face.
        uint leaf = id / 12;
        uint k = min(max(id % 12,1u),10u)-1;
        float f = (leaf + 1) / 8.0;
        float species = floor(tint.w / 64);
        float angle = tint.w - species*64 + leaf * 2.399963;
        float variation = sin(angle*3.7);
        float3 radial = u*cos(angle) + v*sin(angle);
        float3 side = cross(axis,radial);
        float3 dir = normalize(radial + axis*(0.34+0.8*f) - pc.up.xyz*0.22);
        float t = (k >> 1)*0.25;
        float edge = (k & 1) ? 1 : -1;
        float span = a.w*(0.96-0.27*f+0.17*variation);
        float breadth = species==2 ? 0.11 : species==1 ? 0.22 : 0.29;
        float width = 0.012 + breadth*(1.1-0.36*t)*sqrt(4*t*(1-t));
        float3 normal = normalize(cross(dir,side));
        pos = a.xyz + delta*f + span*(dir*t + side*edge*width + normal*0.56*t*(1-t)
                                     - pc.up.xyz*(0.25+0.17*variation)*t*t);
        normal = normalize(normal + dir*(t-0.5) + 0.22*side*edge);
        float lit = dot(normal,pc.sun.xyz);
        float light = 0.32 + 1.02*abs(lit) + 0.17*dot(dir,pc.up.xyz);
        paint = float4(tint.rgb*light*float3(1.0+variation*0.22,1.0+variation*0.08,0.85),1);
        uv = float3(t,edge,0);
    }
    return float4(pos.xy * float2(1,-1) * pc.screen.z * pc.screen.xy,0.00001,pos.z);
}
