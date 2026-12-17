#pragma once

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

namespace bhr::preview {

// One offscreen target per flight sequence. CPU coordinates are relative
// to the camera before conversion to float.
class TerrainRaster
{
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    struct Vertex { glm::vec3 camera, rgb; float water; };
    std::vector<Vertex> vertices;
    struct Quad { glm::vec4 a,b,paint; };
    // Eight push-constant vectors fit the Vulkan 128-byte minimum.
    // up.w, east.w and sun.w hold the three world-space east components.
    struct Params { glm::vec4 screen,sun,lightX,lightY,up,east,eye,weather; };
    static constexpr int shadowSize=3072;
    struct Batch
    {
        std::vector<Quad> cards,wood,sprigs;
        void Clear() { cards.clear(); wood.clear(); sprigs.clear(); }
    };
    std::vector<Batch> batches;
    std::vector<glm::vec4> crowns;
    std::vector<Quad> casters;
    Params params{};
    int columns=0;
    bool closed=false;
    // Occlusion, background transmission, cloud light, density column.
    // Mapped until the next draw. The CPU lighting pass samples this directly.
    std::span<const glm::vec4> lighting;
    TerrainRaster(int width,const std::filesystem::path& shaders);
    ~TerrainRaster();
    void Draw(std::span<float> depth,std::span<glm::vec3> colour,
              std::span<float> water);
};
} // namespace bhr::preview
