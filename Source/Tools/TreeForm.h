#pragma once

#include "Tools/Vegetation.h"

#include <array>
#include <vector>

namespace bhr::preview {

// Unit-height botanical prototypes. Each level reuses the same branches
// and terminal shoots. Coordinates are local east, up and north.
struct TreeForm
{
    using V = glm::dvec3;
    using Species = Vegetation::Species;
    struct Stem { V a,b; double radius; };
    struct Shoot { V centre; double radius, light; };
    struct Cluster { size_t begin, end; double bound; };
    std::vector<Cluster> clusters;
    std::vector<Stem> leader, limbs, twigs;
    std::vector<Shoot> boughs, sprays, leaves;

    static TreeForm Grow(Species species,uint64_t seed)
    {
        TreeForm tree;
        auto unit = [&]{ return Vegetation::Unit(seed++); };
        auto jitter = [&]{ return unit()*2-1; };
        const bool fir = species==Species::Spruce, dry = species==Species::Acacia;
        const V up(0,1,0);
        const V lean = V(jitter(),0,jitter())*(fir ? 0.026 : 0.086);
        const double breadth = 0.73+0.48*unit();
        const double base = fir ? 0.10+0.17*unit() : 0.19+0.18*unit();
        const double top = fir ? 1. : dry ? 0.55 : 0.79;
        const double trunk = (0.009+0.009*unit())*(dry ? 1.35 : 1.);
        const int count = fir ? 24 : dry ? 7 : 11;
        V joint = -0.06*up;
        double azimuth = unit()*6.28;
        for (int i=0; i<=count; ++i)
        {
            const double t = double(i)/count;
            const double h = std::lerp(base,top,t);
            const V next = h*up+lean*h*h+V(jitter(),0,jitter())*(fir ? 0.002 : 0.008);
            tree.leader.push_back({joint,next,trunk*(1-0.87*t)});
            joint = next;
            if (i==count && fir) break;
            azimuth += 2.4+0.57*jitter();
            const V out(std::cos(azimuth),0,std::sin(azimuth));
            const V side(-out.z,0,out.x);
            const double span = breadth*(fir ? 0.23*(1-t) : dry ? 0.52*(1-0.8*t) : 0.33*std::sqrt(1-t))
                              *(0.63+0.42*unit());
            const double rise = fir ? -0.036*(1-t) : (dry ? 0.82 : 0.72+0.19*t)-h+0.065*jitter();
            const V elbow = joint+out*(0.5*span)+up*(rise*(fir ? 1.3 : 0.4))+side*(span*0.16*jitter());
            const V end = joint+out*span+up*rise;
            tree.limbs.push_back({joint,elbow,trunk*(fir ? 0.28 : 0.60)});
            tree.limbs.push_back({elbow,end,trunk*(fir ? 0.15 : 0.36)});
            const double r = (fir ? 0.043+0.044*(1-t) : dry ? 0.145 : 0.132)*breadth;
            const double light = (0.54+0.40*t)*(0.76+0.38*unit());
            tree.boughs.push_back({glm::mix(elbow,end,0.60)+up*(r*0.33),r*1.32,light});
            const size_t first = tree.sprays.size();
            const int forks = fir ? 4 : dry ? 8 : 7;
            for (int j=0;j<forks;++j)
            {
                const V start = glm::mix(elbow,end,(j+unit())/forks);
                const V tip = start+r*(side*((j%2 ? 1. : -1.)*(0.19+0.86*unit()))
                            +out*(0.52*jitter())+up*(fir ? 0.26*jitter() : dry ? 0.24+0.38*unit() : 0.16+0.9*unit()));
                tree.twigs.push_back({start,tip,trunk*0.14});
                const double size = r*(0.5+0.42*unit());
                const double shade = light*(0.74+0.45*unit());
                tree.sprays.push_back({tip,size,shade});
                for (size_t k=0;k<leavesPerShoot;++k)
                {
                    const double a = 2.4*k+0.55*jitter();
                    const double d = std::sqrt(unit());
                    const V dir = out*std::cos(a)+side*std::sin(a);
                    const double lift = fir ? 0.34-0.79*d : (dry ? 0.35 : 0.69)*jitter();
                    const V point = tip+size*(dir*d+up*lift);
                    tree.leaves.push_back({point,size*(0.19+0.22*unit()),shade*(0.62+0.58*unit()+0.22*lift)});
                }
            }
            const V centre = tree.boughs.back().centre;
            double bound = tree.boughs.back().radius;
            for (size_t j=first;j<tree.sprays.size();++j)
                bound = std::max(bound,glm::length(tree.sprays[j].centre-centre)+1.8*tree.sprays[j].radius);
            tree.clusters.push_back({first,tree.sprays.size(),bound});
        }
        return tree;
    }

    static constexpr size_t leavesPerShoot = 14;

    // Small cutout masks are shared across instances. Generate them from
    // overlapping leaflets once, keeping gaps between the outer shoots.
    static float Mask(double u,double v,unsigned variant)
    {
        constexpr int res=32;
        static const auto masks = [] {
            std::array<std::array<float,res*res>,16> all{};
            for (size_t k=0;k<all.size();++k)
            {
                uint64_t seed=universe::detail::IdMix(k);
                auto random=[&]{ return Vegetation::Unit(seed++); };
                for (int leaf=0;leaf<44;++leaf)
                {
                    const double angle = 6.283185*random();
                    const double c=std::cos(angle), s=std::sin(angle);
                    const double reach = 0.81*random();
                    const double length = 0.14+0.16*random(), width = length*(0.3+0.32*random());
                    const float tint = float(0.68+0.62*random());
                    for (int y=0;y<res;++y)
                        for (int x=0;x<res;++x)
                        {
                            const double a=(x+0.5)*2/res-1, b=(y+0.5)*2/res-1;
                            const double along=(a*c+b*s-reach)/length, across=(b*c-a*s)/width;
                            if (along*along+across*across<1) all[k][y*res+x]=tint;
                        }
                }
            }
            return all;
        }();
        const int x=std::clamp(int((u+1)*res/2),0,res-1);
        const int y=std::clamp(int((v+1)*res/2),0,res-1);
        return masks[variant%16][y*res+x];
    }

    static const TreeForm& For(const Vegetation::Tree& tree)
    {
        constexpr size_t variants = 16;
        static const auto forms = [] {
            std::array<TreeForm,3*variants> all;
            for (size_t i=0;i<all.size();++i)
                all[i]=Grow(Species(i/variants),universe::detail::IdMix(i));
            return all;
        }();
        return forms[variants*size_t(tree.species)+tree.id%variants];
    }
};
} // namespace bhr::preview
