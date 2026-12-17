#include "Tools/TerrainRaster.h"
#include "Tools/WorldSurface.h"
#include <gtest/gtest.h>
#include <numbers>
#include <vulkan/vulkan.hpp>

TEST(GpuGrove, CrownFilterAndShootDepth)
{
    using Raster=bhr::preview::TerrainRaster;
    // Odd dimensions put the centre sample exactly on the optical axis
    // and exercise the partial compute workgroups at the image edges.
    constexpr int w=67,h=w*9/16,mid=w*h/2;
    std::unique_ptr<Raster> raster;
    try
    {
        raster=std::make_unique<Raster>(w,std::filesystem::path(BHR_SHADER_DIR)/"Planet");
    }
    catch (const vk::IncompatibleDriverError&) { GTEST_SKIP() << "No Vulkan 1.3 driver"; }
    catch (const std::runtime_error& e)
    {
        if (std::string_view(e.what()).starts_with("No Vulkan 1.3")) GTEST_SKIP() << e.what();
        throw;
    }
    auto& r=*raster;
    r.columns=2;
    r.params={{2.f/w,2.f/h,32,0},{0,0,1,0},{1,0,0,0},{0,1,0,0},{0,1,0,0},{1,0,0,0},{0,0,0,0},{0,0,0,0}};
    for (float y : {-1.f,1.f})
        for (float x : {-1.f,1.f})
            r.vertices.push_back({{x,y,1},{1,0,0},2});
    std::vector<float> depth(w*h),water(w*h);
    std::vector<glm::vec3> colour(w*h);
    // A sub-texel crown covers one of the nine PCF taps. The lower
    // overlapping crown must leave the maximum light-space height intact.
    r.crowns={{1536,1536,1.02f,0.49f},{1536,1536,0.9f,0.49f}};
    r.Draw(depth,colour,water);
    ASSERT_EQ(r.lighting.size(),depth.size());
    EXPECT_NEAR(r.lighting[mid].x,1.f/9,1e-6f);
    EXPECT_FLOAT_EQ(r.lighting.back().x,0);
    EXPECT_FLOAT_EQ(water[mid],2);
    // A branch wider than the filter covers all taps. Clear the
    // underlying crown to isolate the near projection.
    r.crowns.clear();
    r.params.screen.w=1;
    r.casters.push_back({{0,-0.01f,1.02f,0.001f},{0,0.01f,1.02f,-1},{}});
    r.Draw(depth,colour,water);
    EXPECT_NEAR(r.lighting[mid].x,1,1e-6);
    r.casters.clear();
    // The centre ray climbs radially one kilometre. The exact integral
    // is 8*(1-exp(-1/8)). The midpoint error is bounded by 1/(24*24^2*64)
    // plus the fp32 altitude rounding at radius 1024 km.
    r.params.eye={0,0,1024,1024};
    r.params.up={0,0,1,1};
    r.Draw(depth,colour,water);
    EXPECT_NEAR(r.lighting[mid].w,8*(1-std::exp(-1./8)),1./(24*24*24*64)+0.000123/8);
    EXPECT_FLOAT_EQ(r.lighting[mid].y,1);
    EXPECT_FLOAT_EQ(r.lighting[mid].z,0);
    r.params.eye={0,0,0,0};
    r.params.up={0,1,0,0};
    // Compare normal-incidence cloud transmission at independent
    // equatorial longitudes. Keep the mean error under one display code.
    bhr::universe::Star star{};
    star.id=77;
    const auto body=bhr::universe::ReferencePlanets(star).at(2).body;
    const bhr::preview::WorldSurface world(star,body,1.,{},{},0.,0.);
    const auto original=r.params;
    double error=0,minimum=1;
    constexpr int samples=16;
    for (int j=0;j<samples;++j)
    {
        const double angle=2*std::numbers::pi*j/samples;
        const glm::dvec3 n(std::sin(angle),0,std::cos(angle));
        r.params.eye=glm::vec4(n*(world.radius+1),world.radius);
        r.params.weather=glm::vec4(world.offset,world.climate.Water());
        r.params.up={0,0,-1,float(n.z)};
        r.params.sun={0,0,-1,float(-n.x)};
        r.Draw(depth,colour,{});
        const double expected=world.Shadow(n*world.radius,n,1./32);
        minimum=std::min(minimum,expected);
        error+=std::abs(expected-r.lighting[mid].y);
    }
    EXPECT_LT(minimum,0.99);
    EXPECT_LT(error/samples,1./255);
    r.params=original;
    // A central shoot reaches 60 percent of its radius toward the eye.
    r.batches.resize(1);
    r.batches[0].cards.push_back({{w*0.5f,h*0.5f,1,1},{0.5f,0.015625f,0,0},{0,1,0,0}});
    r.crowns.clear();
    r.Draw(depth,colour,water);
    EXPECT_NEAR(depth[mid],1.f/(0.5f-0.6f/64),1e-5f);
    EXPECT_FLOAT_EQ(water[mid],-1);
    EXPECT_NEAR(colour[mid].g,0.79f,1e-5f);
    EXPECT_FLOAT_EQ(r.lighting[mid].x,0);
    r.batches[0].cards[0].b.x=2;
    r.Draw(depth,colour,water);
    EXPECT_FLOAT_EQ(colour[mid].r,1);
    EXPECT_FLOAT_EQ(water[mid],2);

    // A vertical cylinder has a vertex facing the camera at angle zero.
    // The optical axis hits its front surface, not the axial plane.
    auto& batch=r.batches.front();
    batch.Clear();
    batch.wood.push_back({{0,-0.2f,0.5f,0.05f},{0,0.2f,0.5f,0.05f},{1,0,0,0}});
    r.Draw(depth,colour,water);
    EXPECT_NEAR(depth[mid],1.f/0.45f,1e-5f);
    EXPECT_GT(depth[mid],depth[mid+2]);
    EXPECT_FLOAT_EQ(water[mid],-1);
    batch.Clear();
    batch.sprigs.push_back({{0,-0.16f,0.5f,0.12f},{0,0.16f,0.5f,-1},{0,1,0,0}});
    r.Draw(depth,colour,water);
    bool front=false,back=false;
    for (size_t i=0;i<colour.size();++i)
        if (colour[i].g>0)
        {
            front |= depth[i]>2;
            back |= depth[i]<2;
        }
    EXPECT_TRUE(front);
    EXPECT_TRUE(back);
}
