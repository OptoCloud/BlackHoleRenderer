#pragma once

// Table form of GLM's classic 3D Perlin noise (glm/gtc/noise.inl).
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
#include <glm/gtc/noise.hpp>
#include <array>
#include <cmath>

namespace bhr::universe {

// The permutation repeats every 289 lattice coordinates. Store two periods
// so the second and third hash lookups need no remainder operation.
inline const auto& PerlinTables()
{
    using V = glm::dvec3;
    struct Tables
    {
        std::array<int,578> hash;
        std::array<V,289> gradient;
        Tables()
        {
            for (int i=0; i<578; ++i) hash[i] = ((34*i+1)*i)%289;
            for (int i=0; i<289; ++i)
            {
                const double u = i*(1./7);
                const double x = glm::fract(u), y = glm::fract(std::floor(u)*(1./7))-0.5;
                V g(x,y,0.5-std::abs(x)-std::abs(y));
                if (g.z<=0)
                {
                    g.x -= 0.5;
                    g.y -= y>=0 ? 0.5 : -0.5;
                }
                gradient[i] = g*glm::detail::taylorInvSqrt(glm::dot(g,g));
            }
        }
    };
    static const Tables table;
    return table;
}

inline double Perlin(glm::dvec3 position)
{
    using V = glm::dvec3;
    const auto& table=PerlinTables();
    const V cell = glm::floor(position);
    const V f = position-cell;
    const V fade = glm::detail::fade(f);
    // Keep conversions defined even for inputs outside the planetary domain.
    if (!glm::all(glm::lessThan(glm::abs(cell),V(2147483647.)))) return glm::perlin(position);
    auto wrap = [](double x){ const int r = int(x)%289; return r<0 ? r+289 : r; };
    const int x = wrap(cell.x), y = wrap(cell.y), z = wrap(cell.z);
    auto column = [&](int dx,int dy) {
        const int h = table.hash[table.hash[x+dx]+y+dy]+z;
        const V delta(f.x-dx,f.y-dy,f.z);
        const double low = glm::dot(table.gradient[table.hash[h]],delta);
        const double high = glm::dot(table.gradient[table.hash[h+1]],V(delta.x,delta.y,f.z-1));
        return glm::mix(low,high,fade.z);
    };
    return 2.2*glm::mix(glm::mix(column(0,0),column(0,1),fade.y),
                        glm::mix(column(1,0),column(1,1),fade.y),fade.x);
}

} // namespace bhr::universe
