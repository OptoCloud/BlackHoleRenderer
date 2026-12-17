struct Push { float4 eye; float4 controls; float4 light; };
[[vk::push_constant]] Push pc;

struct Vertex
{
    float3 p : POSITION;
    float3 n : NORMAL;
    float4 paint : COLOR0;
};

struct Varyings
{
    float4 clip : SV_Position;
    float3 p : TEXCOORD0;
    float3 n : TEXCOORD1;
    nointerpolation float4 paint : TEXCOORD2;
};

Varyings main(Vertex v)
{
    Varyings o;
    // Needle geometry starts pointing up. Sweep through 250 degrees.
    if (v.paint.w == 4 || v.paint.w == 5)
    {
        bool speed = v.paint.w == 4;
        float2 pivot = float2(speed ? -252 : 252,335)*.85;
        float angle = ((speed ? pc.controls.x : pc.controls.y)-.5)*4.363323;
        float s, c;
        sincos(angle,s,c);
        float2x2 rot = float2x2(c,-s,s,c);
        v.p.xy = pivot + mul(rot,v.p.xy-pivot);
        v.n.xy = mul(rot,v.n.xy);
    }
    if (v.paint.w == 6) v.p.y -= pc.controls.z*46;
    o.p = v.p;
    o.n = v.n;
    o.paint = v.paint;
    float3 q = v.p-pc.eye.xyz;
    o.clip = float4(q.x,q.y*(800.0/450.0),q.z-80,q.z);
    return o;
}
