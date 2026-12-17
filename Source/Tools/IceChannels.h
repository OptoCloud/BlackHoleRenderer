#pragma once

#include "Tools/Fjord.h"
#include "Universe/Climate.h"
#include "Universe/Perlin.h"
#include <unordered_map>

namespace bhr::preview {

// Kilometres in body space. Only the axes and catchment parameters are
// persistent. A spatial index limits each terrain lookup to nearby cuts.
class IceChannels
{
    using V = glm::dvec3;
public:
    struct Axis
    {
        V start, along, across;
        double length, width, phase;
        bool main;
        double Bend(double z) const
        {
            // Diversions around resistant ridges are shared across the
            // valley width. Smaller catchments turn over shorter distances.
            const double t=z/std::sqrt(width);
            return width*(4.8*std::sin(t*0.093+phase)+0.83*std::sin(t*0.32-phase)
                         +0.20*std::sin(t*0.86+phase));
        }
        V Location(double z) const { return start+along*z+across*Bend(z); }
    };
    struct Wall
    {
        V local{0};
        double weight=0, phase=0, incline=0, cone=0;
    };
    std::vector<Axis> axes;

private:
    static constexpr double pitch=32;
    std::unordered_map<uint64_t,std::vector<size_t>> bins;

    static uint64_t Key(glm::ivec3 c)
    {
        return (uint64_t(uint16_t(c.x))<<32)|(uint64_t(uint16_t(c.y))<<16)|uint16_t(c.z);
    }

    void Add(const Axis& a)
    {
        const V end=a.start+a.along*a.length;
        const double margin=11*a.width+1;
        const glm::ivec3 lo(glm::floor((glm::min(a.start,end)-margin)/pitch));
        const glm::ivec3 hi(glm::floor((glm::max(a.start,end)+margin)/pitch));
        for (int z=lo.z;z<=hi.z;++z)
            for (int y=lo.y;y<=hi.y;++y)
                for (int x=lo.x;x<=hi.x;++x)
                    bins[Key({x,y,z})].push_back(axes.size());
        axes.push_back(a);
    }

public:
    IceChannels(const universe::Climate& climate,const universe::BodyTerrain& terrain,double radius,uint64_t id)
    {
        for (const auto& outlet : climate.IceOutlets())
        {
            V wet=outlet.marine, dry=outlet.inland;
            for (int i=0;i<10;++i)
            {
                const V n=glm::normalize(wet+dry);
                if (terrain.SampleLevel(n,1).heightKm>0) dry=n;
                else wet=n;
            }
            const V across=glm::normalize(glm::cross(outlet.inland,wet));
            const V along=glm::cross(wet,across);
            const double extent=glm::length(outlet.inland-wet)*radius;
            if (extent<12 || glm::length(wet-outlet.marine)*radius<4) continue;
            const double strength=std::min(1.,std::sqrt(outlet.discharge));
            const double span=std::min(extent,35+65*strength);
            const double w=0.42+1.12*strength;
            const auto key=universe::detail::IdMix(id+uint64_t((outlet.inland.y+1)*1e7)
                +uint64_t((outlet.inland.x+1)*1e6)*1099511628211ULL);
            const double phase=6.283*universe::detail::UnitFromKey(key);
            const Axis trunk{wet*radius-12.*along,along,across,12+span,w,phase,true};
            Add(trunk);
            // Tributaries join the curved trunk itself. Narrow branches
            // hang above the deeply scoured floor toward their headwalls.
            for (int j=0;j<3+int(key%6);++j)
            {
                auto unit=[&](int i){ return universe::detail::UnitFromKey(key+8*j+i); };
                const double angle=(unit(1)<0.5 ? -1 : 1)*(0.43+0.92*unit(2));
                const V dir=along*std::cos(angle)+across*std::sin(angle);
                const double z=12+span*(0.08+0.61*unit(3));
                Axis arm{trunk.Location(z),dir,glm::cross(dir,wet),span*(0.09+0.28*unit(4)),
                         w*(0.23+0.36*unit(5)),phase+j,false};
                arm.start-=arm.across*arm.Bend(0);
                Add(arm);
            }
        }
    }

    // Unite overlapping troughs without a sharp ridge at the confluence.
    // Limit rounding by the shallower cut so a fading arm leaves no groove.
    static double Join(double original,double a,double b)
    {
        const double depth=original-std::max(a,b);
        if (depth<=0) return std::min(a,b);
        return -Fjord::SmoothMax(-a,-b,std::min(0.18,0.65*depth));
    }

    Wall Carve(V position,double footprint,float& height) const
    {
        constexpr double scale=0.012;
        Wall wall;
        if (footprint>=12 || axes.empty()) return wall;
        const auto bin=bins.find(Key(glm::ivec3(glm::floor(position/pitch))));
        if (bin==bins.end()) return wall;
        const double original=height;
        for (auto i : bin->second)
        {
            const auto& a=axes[i];
            const V delta=position-a.start;
            const double z=glm::dot(delta,a.along);
            if (z<0 || z>=a.length) continue;
            const double along=z/a.length;
            const double x=glm::dot(delta,a.across)-a.Bend(z);
            if (std::abs(x)>=4.5*a.width) continue;
            const double head=glm::smoothstep(0.52,1.,along);
            const double constriction=0.72+0.19*std::sin(z*0.61+a.phase)+0.09*std::sin(z*1.64-a.phase);
            const double w=a.width*(1-0.65*head)*constriction;
            const double lateral=std::abs(x)/w;
            if (lateral>=4.5) continue;
            // A hanging tributary rises and pinches out toward its source.
            // Round the terminus across the valley, including at joins.
            const double cap=along+0.009*lateral*lateral;
            const double taper=glm::smoothstep(0.,2*w,z)*(1-glm::smoothstep(0.58,1.,cap));
            const double coverage=taper*(1-glm::smoothstep(0.6*w,5*w,footprint));
            if (coverage<=0) continue;
            const double side=x>0 ? 1. : -1.;
            const double phase=a.phase+side*3.7;
            const double edge=w*(1+0.18*std::sin(0.89*z+phase)+0.05*std::sin(2.2*z-phase)
                                   +0.085*universe::Perlin(V(z*1.8,phase,2.)));
            const double bend=universe::Perlin(V(z*0.42,phase,1.));
            const double d=std::abs(x)-edge;
            const double incline=glm::smoothstep(-0.7,0.8,0.6*std::sin(z*0.67+phase)+0.68*bend);
            const double cone=0.036+0.021*std::sin(z*2.+phase)+0.012*bend;
            const V local(x/scale,original/scale,z/scale);
            const double toe=cone+0.61*d;
            const double floor=(a.main ? -0.36 : -0.14)*w+(a.main ? 0.14 : 0.38)*along*along
                              +0.12*std::min(1.,lateral*lateral)*w;
            const double top=std::max(0.,original);
            double recess=0;
            if (d>-0.15 && d<1.6 && footprint<0.25)
            {
                Fjord rock;
                rock.phase=phase;
                const auto layer=rock.Bedding(local);
                recess=(0.037*layer.broken+0.012*layer.weakness)*(1-glm::smoothstep(0.08,0.25,footprint))
                       *glm::smoothstep(-0.15,0.,d)*(1-glm::smoothstep(1.25,1.6,d));
            }
            const double slope=0.26+0.78*incline;
            const double rise=std::max(0.,d-recess);
            const double shoulder=2*rise/(slope+std::sqrt(slope*slope+1.52*rise));
            const double face=cone+std::min(0.,d-recess)/slope+shoulder;
            const double joint=universe::Perlin(V(z*2.1,phase,face*3.2))
                              +0.38*universe::Perlin(V(z*6.8,phase,face*7.1));
            // Rounded shoulders above plucked faces. Finite scour leaves
            // elevated valleys where an ice stream could not reach sea level.
            const double budget=(a.main ? 1.65 : 1.15)*std::sqrt(a.width)*(1+0.12*bend);
            const double abrasion=0.085*joint*glm::smoothstep(0.,0.32,face)
                                 *(1-glm::smoothstep(0.08,0.45,footprint));
            const double cut=std::max(floor,Fjord::SmoothMax(toe,face+abrasion,0.045));
            const double apron=universe::Perlin(position/2.1+V(0,0,a.phase));
            const double mask=coverage*(1-glm::smoothstep(1.55,4.4,lateral+apron*0.48));
            const double rounded=-Fjord::SmoothMax(-original,-cut,0.48*w);
            const double carved=std::lerp(original,std::max(original-budget,rounded),mask);
            const double previous=height;
            height=float(Join(original,previous,carved));
            if (carved>=previous) continue;
            wall={{local.x,height/scale,local.z},mask*glm::smoothstep(0.,0.15,top)*glm::smoothstep(0.,0.19,original-carved),phase,incline,cone/scale};
            wall.local.x=side*(76+d/scale);
        }
        if (wall.weight>0) wall.local.y=height/scale;
        return wall;
    }
};
} // namespace bhr::preview
