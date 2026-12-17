#include "UI/CabinMesh.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace bhr {
namespace {

constexpr Vec4 seal(.012f,.014f,.017f,0), shell(.055f,.058f,.063f,0), face(.024f,.027f,.029f,0);
constexpr Vec4 steel(.19f,.18f,.16f,1), trim(.37f,.34f,.27f,1), glass(.004f,.012f,.012f,0);
constexpr Vec4 safety(.63f,.104f,.021f,0), amber(1,.36f,.047f,2), rail(.05f,.05f,.05f,3);
constexpr float tau = 2*std::numbers::pi_v<float>;

Vec3 At(float x,float y,float z)
{
    return {(x-800)*z/800,(y-450)*z/800,z};
}

struct Builder
{
    std::vector<CabinVertex> vertices;

    void Quad(Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec4 paint)
    {
        const Vec3 cross = glm::cross(b-a,c-a);
        if (glm::dot(cross,cross)<1e-10f) return;
        const Vec3 n = glm::normalize(cross);
        for (auto p : {a,b,c}) vertices.push_back({p,n,paint});
        if (d!=a)
            for (auto p : {a,c,d}) vertices.push_back({p,n,paint});
    }

    // A rounded rectangular extrusion with a rolled shoulder. Equal
    // half-extents and a full corner radius produce a turned cylinder.
    void Plate(float x,float y,float z,float w,float h,float r,float depth,Vec4 paint,int steps=4)
    {
        const auto center = At(x,y,z);
        const float bevel = std::min({r*.7f,depth*.45f,5.f});
        auto point = [&](int corner,int i,float inset,float dz) {
            const float angle = (corner+float(i)/steps)*tau/4;
            const float dx = (corner==0 || corner==3 ? 1.f : -1.f)*(w*.5f-r);
            const float dy = (corner<2 ? 1.f : -1.f)*(h*.5f-r);
            return center+Vec3((dx+(r-inset)*std::cos(angle))*z/800,
                               (dy+(r-inset)*std::sin(angle))*z/800,dz);
        };
        for (int k=0;k<4;++k)
            for (int i=0;i<=steps;++i)
            {
                if (i==steps && (k%2 ? h : w)==2*r) continue;
                auto a = [&](float inset,float dz) {return point(k,i,inset,dz);};
                auto b = [&](float inset,float dz) {
                    return i==steps ? point((k+1)%4,0,inset,dz) : point(k,i+1,inset,dz);
                };
                Quad(center,a(bevel,0),b(bevel,0),center,paint);
                Quad(a(bevel,0),b(bevel,0),b(.25f*bevel,.25f*bevel),a(.25f*bevel,.25f*bevel),paint);
                Quad(a(.25f*bevel,.25f*bevel),b(.25f*bevel,.25f*bevel),b(0,bevel),a(0,bevel),paint);
                Quad(a(0,bevel),b(0,bevel),b(0,depth),a(0,depth),paint);
            }
    }

    void Disc(float x,float y,float z,float radius,Vec4 color,int steps=5)
    {
        Plate(x,y,z,2*radius,2*radius,radius,12,color,steps);
    }

    void Beam(Vec3 a, Vec3 b, float radius, Vec4 paint,int sides=16)
    {
        const Vec3 u = glm::normalize(glm::cross(b-a,Vec3(0,0,1)))*radius;
        const Vec3 v = glm::normalize(glm::cross(b-a,u))*radius;
        auto ring = [&](int i) {return u*std::cos(tau*i/sides)+v*std::sin(tau*i/sides);};
        for (int i=0;i<sides;++i)
        {
            const auto p=ring(i), q=ring(i+1);
            Quad(a+p,a+q,b+q,b+p,paint);
            Quad(a,a+p,a+q,a,paint);
            Quad(b,b+p,b+q,b,paint);
        }
    }

    void Bolt(float x,float y,float z)
    {
        Disc(x,y,z,4,seal,3);
        Disc(x,y,z-1,3,steel,3);
        Disc(x,y,z-2,1.6f,seal,2);
    }

    void Screen(float x,float y,float w,float h)
    {
        Plate(x,y,760,w+52,h+54,22,150,seal);
        Plate(x,y,736,w+36,h+36,15,32,steel);
        Plate(x,y,731,w+29,h+29,12,12,face);
        Plate(x,y,730,w,h,9,5,glass);
        for (float i : {-1.f,1.f})
            for (float j : {-1.f,1.f}) Bolt(x+i*(w/2+7),y+j*(h/2+7),727);
    }

    void Gauge(float x, float tag)
    {
        Disc(x,785,745,116,seal,24);
        Disc(x,785,721,109,steel,24);
        Disc(x,785,714,103,trim,24);
        Disc(x,785,707,99,seal,24);
        Disc(x,785,700,94,face,24);
        const auto pivot = At(x,785,680);
        const Vec4 red(.97f,.085f,.008f,tag);
        Beam(pivot+Vec3(0,14,0),pivot-Vec3(0,49,0),1.55f,red,8);
        Disc(x,785,674,11,steel);
        Disc(x,785,670,9,seal);
    }

    void Bow(float side)
    {
        // The crown is close to the pilot. The feet terminate beyond the dash.
        const Vec3 crown=At(800+side*764,-80,555);
        const Vec3 foot=At(800+side*655,759,945);
        auto arch = [&](float t,float shift,float inset=0.f) {
            const auto q=glm::mix(crown,foot,t);
            const float scale=(q.z-inset)/q.z;
            return q*scale+Vec3(shift*side,0,0);
        };
        for (float offset : {0.f,57.f,114.f})
            Beam(arch(0,offset),arch(1,offset),35,shell,8);
        Beam(arch(0,-32),arch(1,-32),12,seal);
        Beam(arch(0,-42,60),arch(1,-42,60),3,rail);
        for (float offset : {-16.f,11.f,34.f})
        {
            Beam(arch(0,offset,74),arch(1,offset,74),10,seal);
            Beam(arch(0,offset,98),arch(1,offset,98),6,offset==11 ? steel : face);
        }
        for (int j=0;j<4;++j)
        {
            const float t=.17f+j*.203f;
            const auto loc=arch(t,10,129);
            const float x=800+800*loc.x/loc.z, y=450+800*loc.y/loc.z;
            Plate(x,y,loc.z,105,40,7,37,shell);
            Bolt(x-39,y,loc.z-1);
            Bolt(x+39,y,loc.z-1);
            Plate(x,y,loc.z-2,47,14,3,6,seal);
            for (int k=-2;k<3;++k)
                Plate(x+k*8,y,loc.z-3,4,7,1,3,j==1 ? amber : steel);
        }
        const auto shoulder=arch(.16f,0);
        Beam(shoulder,At(800+side*451,-65,423),37,seal);
        Beam(arch(.158f,-10,42),At(800+side*438,-65,395),23,shell);
        Beam(arch(.16f,-13,72),At(800+side*442,-69,375),5,steel);
        Beam(arch(.80f,-18),At(800+side*416,684,899),23,seal);
        Beam(arch(.80f,-18,31),At(800+side*416,685,855),11,steel);
        // A recessed grab handle with two returns to the lower pillar.
        const auto top=arch(.47f,-66,114), bottom=arch(.71f,-66,114);
        Beam(top,bottom,8,steel);
        for (const auto end : {top,bottom})
        {
            Beam(end,end+Vec3(side*53,0,42),9,steel);
            Beam(end,end+Vec3(side*19,0,15),11,seal);
        }
        for (int j=0;j<12;++j)
        {
            const auto left=glm::mix(top,bottom,.18f+j*.05f);
            const auto right=glm::mix(top,bottom,.227f+j*.05f);
            Beam(left,right,10,face,12);
        }
    }

    void Switches(float x)
    {
        Plate(x,793,734,155,192,12,130,shell);
        for (int j=0;j<3;++j)
        {
            const float u=x-44+j*44;
            Plate(u,728,720,37,19,4,20,seal);
            Plate(u,728,717,29,12,2,5,j==1 ? face : amber);
            for (float y : {771.f,833.f})
            {
                Plate(u,y,720,35,52,5,18,seal);
                Plate(u,y,708,29,42,4,17,face);
                Plate(u,y-10,705,17,3,1,4,steel);
            }
        }
    }
};

} // namespace

std::vector<CabinVertex> BuildCabinMesh()
{
    Builder b;
    b.vertices.reserve(200000);
    b.Plate(800,939,945,2300,518,80,230,seal);
    b.Plate(800,946,900,2100,493,65,140,shell);
    b.Plate(800,733,880,1950,14,5,45,steel);
    for (float side : {-1.f,1.f}) b.Bow(side);
    // Glare hood and stitched leading edge above the main cluster.
    b.Plate(800,859,815,838,396,78,130,seal);
    b.Plate(800,680,790,751,30,14,64,face);
    b.Plate(800,852,818,763,366,70,160,face);
    b.Plate(800,852,798,747,350,62,33,shell);
    b.Gauge(548,4);
    b.Gauge(1052,5);
    b.Screen(800,778,207,137);
    b.Screen(1362,785,307,131);
    b.Switches(315);
    b.Plate(150,806,751,146,215,17,132,shell);
    b.Plate(150,808,739,126,195,13,17,face);
    for (int x : {102,198})
        for (int y : {725,883}) b.Bolt(float(x),float(y),736);
    b.Plate(150,812,733,56,170,16,24,seal);
    b.Plate(150,798,680,24,107,7,70,face);
    b.Plate(150,786,646,118,43,14,44,Vec4(.046f,.042f,.036f,6));
    for (int i=0;i<9;++i) b.Plate(108,740+i*15,737,i%2 ? 9 : 16,2,1,3,trim);
    for (float edge : {132.f,168.f})
        b.Plate(edge,789,645,4,39,2,3,Vec4(.14f,.11f,.09f,6));
    b.Plate(800,872,740,207,34,5,80,seal);
    b.Plate(1567,817,730,60,164,10,100,seal);
    for (int y : {759,850})
        b.Plate(1567,float(y),712,52,12,4,24,steel);
    b.Plate(1567,803,709,36,68,7,16,safety);
    for (int y : {789,800,811})
        b.Plate(1567,float(y),707,26,4,1,4,face);
    for (int i=0;i<5;++i)
    {
        b.Plate(1215+i*72,880,727,56,26,5,23,seal);
        b.Plate(1215+i*72,880,718,49,19,3,12,shell);
        b.Plate(1215+i*72,879,716,22,3,1,3,i==0 ? amber : steel);
    }
    return std::move(b.vertices);
}

} // namespace bhr
