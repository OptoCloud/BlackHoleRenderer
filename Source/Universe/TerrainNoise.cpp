// SIMD implementation of GLM's 3D simplex algorithm (glm/gtc/noise.inl).
/*
Copyright (c) 2005 - G-Truc Creation

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
*/
#include "Universe/TerrainNoise.h"

#include <array>
#include <hwy/foreach_target.h>
#include <hwy/highway.h>

HWY_BEFORE_NAMESPACE();
namespace bhr::universe::detail::HWY_NAMESPACE {
namespace hn = hwy::HWY_NAMESPACE;

// One independent octave per lane. Preserve GLM's permutation, comparison
// ties, gradient normalization and final sum for cache compatibility.
template<class D, class V>
V Simplex(D d, V x, V y, V z)
{
    auto c = [d](float value){ return hn::Set(d,value); };
    const auto zero = c(0), one = c(1), half = c(0.5f);
    const auto third = c(1.f/3), sixth = c(1.f/6);
    const auto skew = x*third+y*third+z*third;
    auto i = hn::Floor(x+skew), j = hn::Floor(y+skew), k = hn::Floor(z+skew);
    const auto unskew = i*sixth+j*sixth+k*sixth;
    x = x-i+unskew;
    y = y-j+unskew;
    z = z-k+unskew;
    const auto xy = hn::IfThenElse(x>=y,one,zero);
    const auto yz = hn::IfThenElse(y>=z,one,zero);
    const auto zx = hn::IfThenElse(z>=x,one,zero);
    auto wrap = [&](V a){ return a-hn::Floor(a*c(1.f/289))*c(289); };
    auto hash = [&](V a){ return wrap((a*c(34)+one)*a); };
    i = wrap(i);
    j = wrap(j);
    k = wrap(k);
    auto corner = [&](V a,V b,V e,V u,V v,V w){
        const auto p = hash(hash(hash(k+e)+j+b)+i+a);
        const auto step = c(1.f/7);
        const auto index = p-c(49)*hn::Floor(p*step*step);
        const auto row = hn::Floor(index*step);
        const auto col = hn::Floor(index-c(7)*row);
        auto gradient = [&](V t){ return t*(c(2)*step)+(half*step-one); };
        auto gx = gradient(row), gy = gradient(col);
        const auto gz = one-hn::Abs(gx)-hn::Abs(gy);
        auto fold = [&](V g){
            return g-hn::IfThenElse(gz<=zero,hn::Floor(g)*c(2)+one,zero);
        };
        gx = fold(gx);
        gy = fold(gy);
        const auto norm = c(1.79284291400159f)-c(0.85373472095314f)*(gx*gx+gy*gy+gz*gz);
        const auto m = hn::Max(zero,c(0.6f)-(u*u+v*v+w*w));
        return ((m*m)*(m*m))*(gx*norm*u+gy*norm*v+gz*norm*w);
    };
    auto inner = [&](V a,V b,V e,V offset){
        return corner(a,b,e,x-a+offset,y-b+offset,z-e+offset);
    };
    const auto n0 = corner(zero,zero,zero,x,y,z);
    const auto n1 = inner(hn::Min(xy,one-zx),hn::Min(yz,one-xy),hn::Min(zx,one-yz),sixth);
    const auto n2 = inner(hn::Max(xy,one-zx),hn::Max(yz,one-xy),hn::Max(zx,one-yz),third);
    const auto n3 = corner(one,one,one,x-half,y-half,z-half);
    // GLM compute_dot<vec<4>> uses a left fold only on MSVC.
#ifdef _MSC_VER
    return c(42)*(n0+n1+n2+n3);
#else
    return c(42)*((n0+n1)+(n2+n3));
#endif
}

void Evaluate(const float* x,const float* y,const float* z,float* result,size_t count)
{
    const hn::CappedTag<float,16> d;
    const size_t lanes = hn::Lanes(d);
    size_t i = 0;
    for (; i+lanes<=count; i+=lanes)
        hn::StoreU(Simplex(d,hn::LoadU(d,x+i),hn::LoadU(d,y+i),hn::LoadU(d,z+i)),d,result+i);
    if (i<count)
    {
        auto load = [&](const float* p){ return hn::LoadN(d,p+i,count-i); };
        hn::StoreN(Simplex(d,load(x),load(y),load(z)),d,result+i,count-i);
    }
}

const char* Target() { return hwy::TargetName(HWY_TARGET); }
} // namespace bhr::universe::detail::HWY_NAMESPACE
HWY_AFTER_NAMESPACE();

#if HWY_ONCE
namespace bhr::universe::detail {
HWY_EXPORT(Evaluate);
HWY_EXPORT(Target);

const char* TerrainTarget() { return HWY_DYNAMIC_DISPATCH(Target)(); }

NoiseFields ContinentalNoise(DVec3 p)
{
    std::array<float,64> x,y,z,samples;
    size_t index = 0;
    EvaluateFields(p,[&](DVec3 point,int count){
        return AccumulateNoise(point,count,[&](glm::vec3 v){
            x.at(index) = v.x;
            y[index] = v.y;
            z[index++] = v.z;
            return 0.f;
        });
    });
    HWY_DYNAMIC_DISPATCH(Evaluate)(x.data(),y.data(),z.data(),samples.data(),index);
    index = 0;
    return EvaluateFields(p,[&](DVec3 point,int count){
        return AccumulateNoise(point,count,[&](glm::vec3){ return samples[index++]; });
    });
}
} // namespace bhr::universe::detail
#endif
