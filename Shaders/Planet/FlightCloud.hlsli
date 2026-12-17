// Same 289-period gradient table and interpolation as Universe/Perlin.h.
[[vk::binding(4,0)]] StructuredBuffer<float4> lattice;

uint Hash(uint i) { return uint(lattice[i % 289].w); }

float Column(uint3 cell,float3 f,uint2 d,float z)
{
    uint h = Hash(Hash(cell.x+d.x)+cell.y+d.y)+cell.z;
    float3 delta = f-float3(d,0);
    return lerp(dot(lattice[Hash(h)].xyz,delta),
                dot(lattice[Hash(h+1)].xyz,delta-float3(0,0,1)),z);
}

float Noise(float3 p)
{
    float3 f = frac(p);
    uint3 c = uint3((int3(floor(p)) % 289 + 289) % 289);
    float3 t = f*f*f*(f*(f*6-15)+10);
    return 2.2*lerp(lerp(Column(c,f,uint2(0,0),t.z),Column(c,f,uint2(0,1),t.z),t.y),
                    lerp(Column(c,f,uint2(1,0),t.z),Column(c,f,uint2(1,1),t.z),t.y),t.x);
}

float Coverage(float3 n,bool upper,float footprint)
{
    float lat=abs(n.y), west=smoothstep(0.37,0.72,lat);
    float angle=1.13*n.y*n.y+0.043*Noise(n*7+pc.weather.xyz);
    float s,c;
    sincos(angle,s,c);
    float3 wind=float3(n.x*c+n.z*s,n.y,n.z*c-n.x*s);
    float3 q=wind*6+pc.weather.xyz+(upper?8.7:0);
    float3 curl=float3(Noise(q+3),Noise(q*1.7),Noise(q-11));
    float3 field=q+curl*(0.125+0.21*west);
    float density=0;
    if (upper)
    {
        float warp=Noise(field*1.7);
        float3 band=wind*float3(4,18.4,4)+pc.weather.xyz+0.19*curl+float3(wind.z,0.54,-wind.x)*warp;
        float front=smoothstep(-0.26,0.38,Noise(field)+0.18*west);
        float gain=0.62;
        [loop] for (float k=1;k<=32 && k*footprint<320;k*=2)
        {
            density+=gain*Noise(band*k)*(1-smoothstep(0.2,1,k*footprint/320));
            gain*=0.68;
        }
        return 0.42*pc.weather.w*front*smoothstep(-0.22,0.55,density+0.08*warp);
    }
    float gain=0.56;
    [loop] for (float k=1;k<=256 && k*footprint<1250;k*=2)
    {
        density+=gain*Noise(field*k+q*(0.17*sqrt(k)));
        gain*=0.74;
    }
    density+=0.12*(1-smoothstep(0.08,0.32,lat))-0.19*smoothstep(0.21,0.40,lat)*(1-west)+0.075*west;
    return pc.weather.w*smoothstep(0.035,0.54,density)*0.97;
}

float3 World(float3 v)
{
    float3 up=normalize(pc.eye.xyz);
    float3 east=float3(pc.up.w,pc.east.w,pc.sun.w);
    return up*dot(v,pc.up.xyz)+east*dot(v,pc.east.xyz)
         - cross(up,east)*dot(v,cross(pc.up.xyz,pc.east.xyz));
}

// Return ground transmission, added cloud radiance and remaining background.
float3 Weather(float3 cameraRay,float range)
{
    float3 result=float3(1,0,1);
    if (pc.weather.w<=0) return result;
    float3 ray=World(cameraRay),sun=World(pc.sun.xyz);
    float3 pos=pc.eye.xyz+range*ray;
    float mu=dot(pos,sun);
    float mid=-dot(pc.eye.xyz,ray);
    [loop] for (int pass=0;pass<2;++pass)
    {
        bool upper=length(pc.eye.xyz)<pc.eye.w+8.6 ? pass==0 : pass==1;
        float shell=pc.eye.w+(upper?8.6:2.7);
        float gap=shell*shell-dot(pos,pos);
        if (range>0 && mu>0 && gap>0)
        {
            float3 n=(pos+sun*(sqrt(mu*mu+gap)-mu))/shell;
            result.x*=1-0.67*Coverage(n,upper,range/pc.screen.z);
        }
        float disc=mid*mid+shell*shell-dot(pc.eye.xyz,pc.eye.xyz);
        if (disc<=0) continue;
        float chord=sqrt(disc);
        float t=mid>chord ? mid-chord : mid+chord;
        if (t<=0 || (range>0 && t>=range)) continue;
        float3 n=(pc.eye.xyz+t*ray)/shell;
        float coverage=Coverage(n,upper,t/pc.screen.z);
        float light=0.13+max(0,dot(sun,n))*(dot(ray,n)>0 ? 0.38 : 1.15);
        result.y=lerp(result.y,light,coverage);
        result.z*=1-coverage;
    }
    return result;
}

// Density integral in equivalent kilometres at sea level. Integrate only
// the visible chord and evaluate altitude relative to closest approach.
float ColumnKm(float3 dir,float range)
{
    if (pc.eye.w<=0) return 0;
    float r=length(pc.eye.xyz);
    float mid=-r*dot(pc.up.xyz,dir);
    float impact=r*length(cross(pc.up.xyz,dir));
    float top=pc.eye.w+90;
    if (impact>=top) return 0;
    float chord=sqrt((top-impact)*(top+impact));
    float entry=max(0,mid-chord);
    float exitKm=range>0 ? min(range,mid+chord) : mid+chord;
    if (exitKm<=entry) return 0;
    float ds=(exitKm-entry)/24;
    float total=0;
    [unroll] for (int k=0;k<24;++k)
    {
        float t=(entry-mid)+(k+0.5)*ds;
        total+=exp(-max(0,sqrt(impact*impact+t*t)-pc.eye.w)/8);
    }
    return ds*total;
}
