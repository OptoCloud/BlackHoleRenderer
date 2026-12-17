#pragma once

#include "Tools/PreviewParallel.h"
#include "Tools/WaterWaves.h"
#include "Tools/TreeForm.h"
#include "Tools/GroveRaster.h"
#include "Tools/TerrainRaster.h"
#include "Assets/ImageWriter.h"
#include <fmt/format.h>
#include <array>
#include <chrono>
#include <climits>
#include <vector>

namespace bhr::preview {

// Double precision body coordinates until projection. The terrain rings
// share their edges exactly and sample fractional tile levels by distance.
class Flight
{
    using V = glm::dvec3;
    using Tree = Vegetation::Tree;
    static constexpr double pi = std::numbers::pi;
    const WorldSurface& world;
    WaterWaves waves;
    int w, h;
    double altitude, focal;
    V eye, forward, right, up, sun;
    std::vector<float> depth;
    std::vector<glm::vec3> colour;
    std::vector<float> waterDepth;
    struct Vertex { V screen, rgb; double water = -1; };
    static constexpr int extent = TerrainRaster::shadowSize;
    std::vector<float> shadows;
    std::span<const glm::vec4> lighting;
    V lightX, lightY;

    V LightSpace(V p) const
    {
        const V d = p-eye;
        return {extent*0.5+glm::dot(d,lightX)*1500,extent*0.5+glm::dot(d,lightY)*1500,glm::dot(d,sun)};
    }

    // Independent of the camera frustum. A tree behind the eye can
    // cast a shadow across the path. Project its branches and sprays.
    void Canopy(TerrainRaster& gpu,const Tree& tree,V root,double size) const
    {
        const auto& form=TreeForm::For(tree);
        const V axis=tree.direction;
        const V e=glm::normalize(V(axis.z,0,-axis.x)), n=glm::cross(axis,e);
        const double phase=2*pi*Vegetation::Unit(tree.id+9);
        const V x=e*std::cos(phase)+n*std::sin(phase);
        const V z=n*std::cos(phase)-e*std::sin(phase);
        auto project=[&](V local,double radius) {
            const V v=root-eye+size*(local.x*x+local.y*axis+local.z*z);
            return glm::vec4(glm::dot(v,lightX),glm::dot(v,lightY),glm::dot(v,sun),radius);
        };
        auto stems=[&](const auto& parts) {
            for (const auto& p : parts)
                gpu.casters.push_back({project(p.a,size*p.radius),project(p.b,-1),glm::vec4(0)});
        };
        stems(form.leader);
        stems(form.limbs);
        for (size_t i=0;i<form.sprays.size();++i)
        {
            const auto& spray=form.sprays[i];
            gpu.casters.push_back({project(spray.centre,size*spray.radius),glm::vec4(0),
                                   glm::vec4(float((tree.id+i)%16),0,0,0)});
        }
    }

    void CrownShadow(const GroveRaster::Crown& crown,GroveRaster::Rows rows)
    {
        const auto& [p,r] = crown;
        for (int y=std::max(rows.begin,int(p.y-r)); y<=std::min(rows.end-1,int(p.y+r)); ++y)
            for (int x=std::max(0,int(p.x-r)); x<=std::min(extent-1,int(p.x+r)); ++x)
            {
                const double d = r*r-(x-p.x)*(x-p.x)-(y-p.y)*(y-p.y);
                if (d<=0) continue;
                auto& z = shadows[y*extent+x];
                z = std::max(z,float(p.z+std::sqrt(d)/1500));
            }
    }

    // Body-space waves stay fixed when the camera rotates.
    double Resolved(double range) const
    {
        return (1-glm::smoothstep(1.,4.,range))*(1-glm::smoothstep(1.25,1.8,altitude));
    }
    V WaterDetail(V point,V paint,double range,double metres) const
    {
        const V n = glm::normalize(point);
        const V view = glm::normalize(eye-point);
        // The footprint stretches along the viewing direction at grazing angles.
        const double flat = std::clamp(glm::dot(n,view),0.,1.);
        const double pixel = 1000*range/(focal*std::sqrt(std::max(0.025,flat)));
        const auto field = waves.Evaluate(n*(world.radius*1000),n,metres,pixel);
        double a = 0, b = 0;
        for (double size : {0.72,0.29,0.105,0.038})
        {
            if (pixel>=size) break;
            const double pass = 1-glm::smoothstep(0.28,1.,pixel/size);
            const V site = point*(1000/size);
            a += pass*universe::Perlin(site+world.offset);
            b += pass*universe::Perlin(site-world.offset);
        }
        const V wave = glm::normalize(n-field.slope+0.077*(world.east*a+world.north*b));
        // As the view skims the water, one pixel spans both sides of
        // distant crests. Converge to the mean normal before aliasing.
        const double coverage = glm::smoothstep(0.007,0.115,flat*focal/420.);
        const V filtered = glm::normalize(glm::mix(n,wave,coverage));
        const double mu = std::clamp(glm::dot(filtered,view),0.,1.);
        const double crest = glm::smoothstep(0.46,0.91,field.crest+0.24*a);
        const double surf = 1-glm::smoothstep(0.6,4.,metres/waves.fetch);
        const double breakup = crest*surf>0 ? universe::Perlin(point*780.+world.offset)+0.5*a : 0;
        const double foam = coverage*crest*surf*glm::smoothstep(0.,0.09,metres)*glm::smoothstep(-0.36,0.23,breakup);
        const double alignment = std::clamp(glm::dot(glm::reflect(-sun,filtered),view),0.,1.);
        const double glint = coverage*std::pow(alignment,1800.)*glm::smoothstep(0.,0.12,mu);
        const double reflected = std::max(0.,glm::dot(glm::reflect(-view,filtered),n));
        const V sky = glm::mix(V(0.128,0.252,0.398),V(0.035,0.091,0.205),glm::smoothstep(0.,0.6,reflected));
        const V water = paint*(1.+0.035*b)+V(0.001,0.012,0.019);
        V wet = glm::mix(water,sky,WorldSurface::WaterFresnel(mu));
        wet += glint*V(1.,0.87,0.64)*glm::smoothstep(0.,0.22,glm::dot(n,sun));
        return glm::mix(wet,V(0.76,0.86,0.87),foam*0.84);
    }
    V Detail(V point,V paint,double range,double metres,int pixel) const
    {
        const double proximity = Resolved(range);
        if (metres>=0 && proximity>0) return glm::mix(paint,WaterDetail(point,paint,range,metres),proximity);
        if (proximity==0 || (lighting.empty() && shadows.empty())) return paint;
        const V p = LightSpace(point);
        double occlusion = lighting.empty() ? 0. : lighting[pixel].x;
        if (lighting.empty() && p.x>1 && p.y>1 && p.x<extent-2 && p.y<extent-2)
        {
            const int k = int(p.y)*extent+int(p.x);
            for (int j=-1;j<=1;++j)
                for (int i=-1;i<=1;++i)
                    occlusion += glm::smoothstep(0.001,0.006,shadows[k+j*extent+i]-p.z)/9;
        }
        double grain = 0;
        for (double scale : {18.,4.,1.,0.28,0.072,0.019})
        {
            const double weight = 1-glm::smoothstep(0.4,1.2,range*1000/(focal*scale));
            if (weight<=0) break;
            grain += weight*universe::Perlin(point*(1000/scale));
        }
        const double shade = (1-0.69*occlusion)*std::clamp(0.87+0.23*grain,0.28,1.58);
        return paint*std::lerp(1.,shade,proximity);
    }
    V Atmosphere(V ray,double range,V surface) const
    {
        // Integrate density along the visible chord only. Use the closest
        // approach as a split point so a long orbital ray resolves the limb.
        const double impact = glm::length(glm::cross(eye,ray));
        const double top = world.radius+90;
        if (impact>=top) return surface;
        const double mid = -glm::dot(eye,ray);
        const double half = std::sqrt((top-impact)*(top+impact));
        const double start = std::max(0.,mid-half);
        const double end = range>0 ? std::min(range,mid+half) : mid+half;
        if (end<=start) return surface;
        const double ds = (end-start)/24;
        double column = 0;
        for (int k=0;k<24;++k)
        {
            const double t = start+(k+0.5)*ds-mid;
            column += ds*std::exp(-std::max(0.,std::sqrt(impact*impact+t*t)-world.radius)/8.);
        }
        return Scatter(ray,column,surface);
    }

    V Scatter(V ray,double column,V surface) const
    {
        const double mu = glm::dot(ray,sun);
        const V transmission = glm::exp(-column*V(0.0058,0.0135,0.0331));
        const V scatter = glm::mix(V(0.052,0.088,0.165),V(0.105,0.256,0.525),
                                   glm::smoothstep(14.,120.,column))*(0.64+0.36*mu*mu);
        return surface*transmission+scatter*(1.-transmission);
    }

    Vertex Project(V point, V albedo) const
    {
        const V d = point-eye;
        const double z = glm::dot(d,forward);
        if (z < 0.00001) return {{glm::dot(d,right),glm::dot(d,up),z-0.00001},albedo};

        return {{w*0.5+focal*glm::dot(d,right)/z,h*0.5-focal*glm::dot(d,up)/z,1/z},
                albedo};
    }

    void Triangle(const Vertex& a, const Vertex& b, const Vertex& c, GroveRaster::Rows rows={0,INT_MAX})
    {
        const auto p = a.screen, q = b.screen, r = c.screen;
        // Behind-plane vertices keep camera coordinates. Clip the polygon
        // before dividing by depth, including branches beside the eye.
        if (std::min({p.z,q.z,r.z}) <= 0)
        {
            if (std::max({p.z,q.z,r.z}) <= 0) return;
            std::array<Vertex,4> clipped{};
            int size = 0;
            auto edge = [&](Vertex from,Vertex to) {
                const bool first = from.screen.z > 0;
                if (first) clipped[size++] = from;
                if (first == (to.screen.z > 0)) return;
                if (!first) std::swap(from,to);
                to.screen.z += 0.00001;
                const V s = from.screen;
                const V local((s.x-w*0.5)/(focal*s.z),(h*0.5-s.y)/(focal*s.z),1/s.z);
                const double t = (local.z-0.00001)/(local.z-to.screen.z);
                const V intersection = glm::mix(local,to.screen,t);
                clipped[size++] = {{w*0.5+focal*intersection.x*1e5,h*0.5-focal*intersection.y*1e5,1e5},
                                    glm::mix(from.rgb,to.rgb,t),std::lerp(from.water,to.water,t)};
            };
            edge(a,b);
            edge(b,c);
            edge(c,a);
            for (int i=2;i<size;++i) Triangle(clipped[0],clipped[i-1],clipped[i],rows);
            return;
        }
        const double area = (q.x-p.x)*(r.y-p.y)-(q.y-p.y)*(r.x-p.x);
        if (std::abs(area)<1e-10) return;
        const int x0 = int(std::clamp(std::min({p.x,q.x,r.x}),0.,double(w)));
        const int x1 = int(std::clamp(std::max({p.x,q.x,r.x})+1,0.,double(w)));
        const int y0 = int(std::clamp(std::min({p.y,q.y,r.y}),0.,double(h)));
        const int y1 = int(std::clamp(std::max({p.y,q.y,r.y})+1,0.,double(h)));
        for (int y=std::max(y0,rows.begin); y<std::min(y1,rows.end); ++y)
            for (int x=x0; x<x1; ++x)
            {
                const double u = ((x+0.5-p.x)*(r.y-p.y)-(y+0.5-p.y)*(r.x-p.x))/area;
                const double v = ((y+0.5-p.y)*(q.x-p.x)-(x+0.5-p.x)*(q.y-p.y))/area;
                const double t = 1-u-v;
                if (std::min({t,u,v}) < -1e-9) continue;
                const double inv = t*p.z+u*q.z+v*r.z;
                const int k = y*w+x;
                if (inv <= depth[k]) continue;
                depth[k] = float(inv);
                if (!waterDepth.empty()) waterDepth[k]=float((a.water*t*p.z+b.water*u*q.z+c.water*v*r.z)/inv);
                colour[k] = glm::vec3((a.rgb*(t*p.z)+b.rgb*(u*q.z)+c.rgb*(v*r.z))/inv);
            }
    }
    V Orbit(V point,double range) const
    {
        const V n = glm::normalize(point);
        const double footprint = std::max({0.08,range/focal,range/480.});
        const double lod = std::clamp(std::log2(pi*world.radius/(64*footprint)),0.,8.);
        const auto p = world.At(n,footprint,lod);
        const double step = footprint/world.radius;
        const V east = glm::normalize(glm::cross(std::abs(n.y)<0.99 ? V(0,1,0) : V(1,0,0),n));
        const V north = glm::cross(n,east);
        auto delta = [&](V dir) {
            if (p.wall.weight>0 || (p.habitat.env.formerIce>0.1 && footprint<2))
                return (world.At(glm::normalize(n+dir*step),footprint,lod).ground.heightKm
                       -world.At(glm::normalize(n-dir*step),footprint,lod).ground.heightKm)/(2*footprint);
            return (world.terrain.SampleAt(glm::normalize(n+dir*step),lod).heightKm
                   -world.terrain.SampleAt(glm::normalize(n-dir*step),lod).heightKm)/(2*footprint);
        };
        const bool sea = world.Submerged(p);
        const V normal = sea ? n : glm::normalize(n-delta(east)*east-delta(north)*north);
        V base = sea ? world.Water(n,p,glm::normalize(eye-point),sun,footprint) : world.Regional(n,p,footprint);
        if (!sea) base=WorldSurface::Cliff(p,V(0,glm::dot(n,normal),0),0,base);
        const double light = 0.12+0.91*std::max(0.,glm::dot(normal,sun));
        return base*light;
    }
    V Clouds(V ray,double range,V colourIn) const
    {
        const double mid = -glm::dot(eye,ray);
        const double impact2 = glm::dot(eye,eye)-mid*mid;
        // Composite from far to near, reversing order beneath the decks.
        for (bool pass : {false,true})
        {
            const bool upper = glm::length(eye)<world.radius+WorldSurface::CloudHeight(true) ? !pass : pass;
            const double radius = world.radius+WorldSurface::CloudHeight(upper);
            if (impact2>=radius*radius) continue;
            const double half = std::sqrt(radius*radius-impact2);
            const double t = mid-half>0 ? mid-half : mid+half;
            if (t<=0 || (range>0 && t>=range)) continue;
            const V n = (eye+t*ray)/radius;
            const double coverage = world.Cloud(n,upper,t/focal);
            const double mu = glm::dot(n,sun);
            const double illumination = 0.13+std::max(0.,mu)*(glm::dot(ray,n)>0 ? 0.38 : 1.15);
            colourIn = glm::mix(colourIn,V(0.93,0.96,1)*illumination,coverage);
        }
        return colourIn;
    }

    void Terrain(TerrainRaster* gpu)
    {
        if (gpu) gpu->vertices.clear();
        struct Ground
        {
            V pos, n, base;
            Vertex vertex;
            double water = -1;
            IceChannels::Wall wall{};
            double grain = 0; bool cold = false;
        };
        // Geometry only resolves the silhouette and depth. The colour pass
        // samples terrain independently at the projected pixel footprint.
        const int count = std::clamp(w/2,256,768);
        // Project the camera frustum onto the tangent plane. When the
        // vertical field includes nadir or zenith, keep the complete ring.
        const double vertical = std::abs(glm::dot(forward,world.centre));
        const double nearest = std::sqrt(std::max(0.,1-vertical*vertical))-vertical*h/(2*focal);
        const double spread = nearest<=0 ? pi : std::atan2(w/(2*focal),nearest);
        const double heading = std::atan2(glm::dot(forward,world.east),glm::dot(forward,world.north));
        const int middle = int(std::round(heading*count/(2*pi)));
        const int half = int(std::ceil(spread*count/(2*pi)))+2;
        // A guard sample on each side supplies the boundary normals.
        const int samples = std::min(count,2*half+1);
        // Generate a bounded batch of rings in parallel. Rasterize in the
        // original order so adjacent rings share normals and depth ties.
        constexpr int batch = 16;
        std::vector<Ground> prev(samples);
        std::array<std::vector<Ground>,batch> rings;
        for (auto& ring : rings) ring.resize(samples);
        std::vector<V> directions(samples);
        for (int i=0;i<samples;++i)
        {
            const double b = (i+middle-half)*2*pi/count;
            directions[i]=world.east*std::sin(b)+world.north*std::cos(b);
        }
        const double limit = world.radius * std::min(1.58,std::acos(std::min(1.,world.radius/glm::length(eye)))+0.075);
        const double spacing = pi*world.radius/64;
        for (double distance=0; distance<limit;)
        {
            std::array<double,batch> radii{};
            int countInBatch = 0;
            while (distance<limit && countInBatch<batch)
            {
                radii[countInBatch++] = distance;
                distance += std::max(0.0005,std::hypot(altitude,distance)*3.8/count);
            }
            // Neighbouring rings tend to hit the same tile. Give each
            // worker a different angular sector before moving outward.
            const int sectors = std::clamp(samples/24,1,16);
            PreviewFor(countInBatch*sectors,[&](int job) {
                const int ring = job/sectors, sector = job%sectors;
                auto& row = rings[ring];
                const double d = radii[ring];
                const double a = d/world.radius;
                const double range = std::hypot(d,altitude);
                const double footprint = std::max(WorldSurface::cellKm,range*4/std::max(768,w));
                const double lod = std::clamp(std::log2(spacing/footprint),0.,8.);
                const double cs=std::cos(a),sn=std::sin(a);
                for (int i=samples*sector/sectors; i<samples*(sector+1)/sectors; ++i)
                {
                    const V n = world.centre*cs+directions[i]*sn;
                    const auto p = world.At(n,footprint,lod);
                    const bool ocean = world.Submerged(p);
                    const double elevation = world.SurfaceKm(p);
                    if (range>20)
                    {
                        row[i] = {n*(world.radius+elevation),n,V(0),{}};
                        continue;
                    }
                    const double grain = universe::Perlin(n*(world.radius*23)+world.offset)*(1-glm::smoothstep(0.01,0.11,range/count));
                    const bool liquid = ocean && world.SurfaceIce(n,p.habitat.env,footprint)<0.5;
                    const double metres = liquid ? 1000*(elevation-p.ground.heightKm) : -1.;
                    V base = ocean ? world.Water(n,p,glm::normalize(eye-n*(world.radius+elevation)),sun,
                                                 footprint,liquid ? Resolved(range) : 0.)
                                   : WorldSurface::Material(p,0,grain);
                    double height = elevation;
                    if (metres>0 && range<4)
                    {
                        const double cell = std::max(0.5,2*pi*range*1000/count);
                        height += 0.001*Resolved(range)*waves.Evaluate(n*(world.radius*1000),n,metres,cell).height;
                    }
                    row[i] = {n*(world.radius+height),n,base,{},metres,
                              ocean ? IceChannels::Wall{} : p.wall,grain,p.habitat.env.temperature<-3};
                }
            });
            for (int ring=0;ring<countInBatch;++ring)
            {
                auto& row = rings[ring];
                const double d = radii[ring];
                const bool lit=std::hypot(d,altitude)<=20;
                for (int i=0; i<samples; ++i)
                {
                    auto& g = row[i];
                    V normal = g.n;
                    if (lit && d>0)
                    {
                        const V tangent = row[(i+1)%samples].pos-row[(i+samples-1)%samples].pos;
                        const V slope = glm::cross(tangent,g.pos-prev[i].pos);
                        if (glm::length(slope)>1e-16) normal = glm::normalize(slope);
                        if (glm::dot(normal,g.n)<0) normal = -normal;
                    }
                    if (g.wall.weight>0)
                        g.base=WorldSurface::Cliff(g.wall,V(0,glm::dot(normal,g.n),0),g.grain,g.base,g.cold);
                    const double light = 0.19+0.97*std::max(0.,glm::dot(normal,sun));
                    if (gpu)
                    {
                        const V v=g.pos-eye;
                        const V camera(2*focal*glm::dot(v,right)/w,-2*focal*glm::dot(v,up)/h,glm::dot(v,forward));
                        gpu->vertices.push_back({glm::vec3(camera),glm::vec3(g.base*light),float(g.water)});
                    }
                    else { g.vertex=Project(g.pos,g.base*light); g.vertex.water=g.water; }
                }
                if (!gpu && d>0)
                    for (int i=0; i<samples; ++i)
                    {
                        if (samples<count && i==samples-1) break;
                        const int j = (i+1)%samples;
                        Triangle(prev[i].vertex,row[i].vertex,row[j].vertex);
                        Triangle(prev[i].vertex,row[j].vertex,prev[j].vertex);
                    }
                row.swap(prev);
            }
        }
        if (gpu) { gpu->columns=samples; gpu->closed=samples==count; }
    }

#include "Tools/FlightGrove.inl"

public:
    Flight(const WorldSurface& surface,int width,double km,double pitch,double bearing,double elevation)
        : world(surface), waves(surface.offset,surface.At(surface.centre,WorldSurface::cellKm,8).habitat.env.lakeBankKm>0),
          w(width),h(width*9/16),altitude(km),focal(h*0.92),depth(w*h),colour(w*h)
    {
        const auto ground = world.At(world.centre,WorldSurface::cellKm,8);
        const double base = world.SurfaceKm(ground);
        eye = world.centre*(world.radius+base+km);
        right = world.east*std::cos(bearing)-world.north*std::sin(bearing);
        const V heading = glm::cross(world.centre,right);
        forward = heading*std::cos(pitch)-world.centre*std::sin(pitch);
        up = glm::cross(right,forward);
        sun = world.centre*std::sin(elevation)+glm::normalize(world.north-0.7*world.east)*std::cos(elevation);
    }

    // One cache per fixed landing coordinate, seed and climate scenario.
    struct Grove { std::vector<Tree> instances; GroveRaster raster; bool ready = false; };

    bool Render(uint64_t seed,const std::string& path,Grove& grove,TerrainRaster* gpu)
    {
        using Clock = std::chrono::steady_clock;
        const auto start = Clock::now();
        if (altitude<1.8) waterDepth.assign(w*h,-1.f);
        Terrain(gpu);
        const auto terrainEnd = Clock::now();
        lightX = glm::normalize(glm::cross(sun,world.east));
        lightY = glm::cross(sun,lightX);
        auto surveyEnd = terrainEnd;
        if (gpu)
        {
            gpu->crowns.clear();
            gpu->casters.clear();
            for (auto& batch : gpu->batches) batch.Clear();
            auto basis=[&](V v){ return glm::vec4(glm::dot(v,right),glm::dot(v,up),glm::dot(v,forward),0); };
            gpu->params={glm::vec4(2./w,2./h,focal,1),basis(sun),basis(lightX),basis(lightY),
                         basis(world.centre),basis(world.east),glm::vec4(eye,world.radius),
                         glm::vec4(world.offset,world.climate.Water())};
            gpu->params.up.w=float(world.east.x);
            gpu->params.east.w=float(world.east.y);
            gpu->params.sun.w=float(world.east.z);
        }
        else if (altitude<1.8)
        {
            shadows.assign(extent*extent,-100.f);
        }
        if (altitude<1.8)
        {
            if (!grove.ready)
            {
                std::vector<std::pair<uint64_t,V>> candidates;
                candidates.reserve(size_t(pi*std::pow(1.8/Vegetation::spacingKm,2)));
                Vegetation::Cells(world.centre,world.radius,1.8,seed,[&](uint64_t id,V n) {
                    candidates.emplace_back(id,n);
                });
                std::vector<std::optional<Tree>> trees(candidates.size());
                PreviewFor(int((trees.size()+127)/128),[&](int batch) {
                    const size_t first = size_t(batch)*128;
                    for (size_t i=first;i<std::min(first+128,trees.size());++i)
                        trees[i]=Vegetation::Grow(world,candidates[i].first,candidates[i].second);
                });
                grove.instances.reserve(std::count_if(trees.begin(),trees.end(),[](const auto& t){ return t.has_value(); }));
                for (const auto& tree : trees) if (tree) grove.instances.push_back(*tree);
                std::sort(grove.instances.begin(),grove.instances.end(),[&](const Tree& a,const Tree& b) {
                    return glm::dot(a.direction,world.centre)>glm::dot(b.direction,world.centre);
                });
                grove.ready = true;
            }
            surveyEnd = Clock::now();
            auto& raster=grove.raster;
            std::vector<GroveRaster::Plant> visibleTrees;
            raster.trees.Reset(h);
            raster.shadows.Reset(extent);
            for (const auto& tree : grove.instances)
            {
                const V pos = tree.direction*(world.radius+tree.baseKm)-eye;
                const double fade = 1-glm::smoothstep(0.85,1.8,glm::length(pos));
                if (fade<=0.01) continue;
                const double z = glm::dot(pos,forward);
                const bool visible=z>-0.025 && std::abs(glm::dot(pos,right))<z*w/(2*focal)+0.03 &&
                    std::abs(glm::dot(pos,up))<z*h/(2*focal)+0.03;
                const double size=tree.heightKm*fade;
                const auto axis=tree.direction;
                const auto root=axis*(world.radius+tree.baseKm);
                if (visible && gpu) visibleTrees.push_back({&tree,fade,0,w-1});
                else if (visible)
                {
                    const V c=root+axis*(0.5*size)-eye;
                    raster.Queue(tree,fade,glm::dot(c,forward),glm::dot(c,right),glm::dot(c,up),focal,w,h);
                }
                const bool fir=tree.species==Vegetation::Species::Spruce;
                const bool dry=tree.species==Vegetation::Species::Acacia;
                const V p=LightSpace(visible ? root+axis*size*0.66 : eye+pos+axis*(0.66*tree.heightKm));
                const double r=1500*(visible ? size*(fir ? 0.21 : dry ? 0.45 : 0.32) : 0.32*tree.heightKm*fade);
                if (p.x+r<0 || p.x-r>=extent || p.y+r<0 || p.y-r>=extent) continue;
                if (gpu)
                {
                    gpu->crowns.emplace_back(p,r);
                    const double reach=1500*(0.064+1.4*size);
                    if (std::max(std::abs(p.x-1536),std::abs(p.y-1536))<reach)
                        Canopy(*gpu,tree,root,size);
                }
                else raster.shadows.Add(std::max(0,int(p.y-r)),std::min(extent-1,int(p.y+r)),{p,r});
            }
            if (gpu)
            {
                constexpr size_t chunk=64;
                const size_t count=(visibleTrees.size()+chunk-1)/chunk;
                if (gpu->batches.size()<count) gpu->batches.resize(count);
                PreviewFor(int(count),[&](int j) {
                    const size_t first=j*chunk;
                    for (size_t i=first;i<std::min(first+chunk,visibleTrees.size());++i)
                        Plant(visibleTrees[i],{0,h},&gpu->batches[j]);
                });
            }
            else
            {
                raster.shadows.Render(extent,[&](const auto& item,auto rows){ CrownShadow(item,rows); });
                raster.trees.Render(h,[&](const auto& item,auto rows){ Plant(item,rows); });
            }
        }
        const auto drawStart=Clock::now();
        if (gpu)
        {
            gpu->Draw(depth,colour,waterDepth);
            lighting=gpu->lighting;
        }
        const auto treesEnd = Clock::now();
        std::vector<uint8_t> rgb(3*w*h);
        PreviewFor(h,[&](int y) {
            for (int x=0; x<w; ++x)
            {
                const int i=y*w+x;
                const V ray = glm::normalize(forward*focal+right*(x+0.5-w*0.5)+up*(h*0.5-y-0.5));
                const double range = depth[i]>0 ? 1./(depth[i]*glm::dot(ray,forward)) : 0;
                V c = depth[i]>0 ? Detail(eye+ray*range,V(colour[i]),range,waterDepth.empty() ? -1 : waterDepth[i],i) : V(0);
                if (range>1)
                    c = glm::mix(c,Orbit(eye+ray*range,range),glm::smoothstep(1.,8.,range));
                if (lighting.empty())
                {
                    if (range>0) c*=world.Shadow(eye+ray*range,sun,range/focal);
                    c=Atmosphere(ray,range,Clouds(ray,range,c));
                }
                else
                {
                    const auto l=lighting[i];
                    c=Scatter(ray,l.w,c*double(l.y)+V(0.93,0.96,1)*double(l.z));
                }
                for (int j=0; j<3; ++j)
                    rgb[3*i+j]=uint8_t(255*std::pow(1-std::exp(-2.9*std::max(0.,c[j])),1/2.2)+0.5);
            }
        });
        auto ms = [](auto duration) { return std::chrono::duration<double,std::milli>(duration).count(); };
        if (gpu) fmt::print("Combined Vulkan raster and transfers {:.1f} ms (included in terrain)\n",ms(treesEnd-drawStart));
        if (altitude<1.8) fmt::print("Grove {} trees, setup {:.1f} ms, {} {:.1f} ms\n",
            grove.instances.size(),ms(surveyEnd-terrainEnd),gpu ? "instance prep" : "drawing",ms(drawStart-surveyEnd));
        fmt::print("Terrain {:.1f} ms, vegetation {:.1f} ms, shading {:.1f} ms, new tiles {}\n",
                   ms(terrainEnd-start)+ms(treesEnd-drawStart),ms(drawStart-terrainEnd),ms(Clock::now()-treesEnd),world.terrain.GeneratedTiles());
        return bhr::WritePngRgb8(path,w,h,rgb.data());
    }
};

} // namespace bhr::preview
