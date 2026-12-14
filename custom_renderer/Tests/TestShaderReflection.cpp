// SPIRV-Reflect over the compiled shaders, CPU only. Passes build their descriptor set
// layouts from reflection (Renderer/ComputePass), so a binding the shader does not use is
// missing from the layout, and the descriptor write the C++ does for it faults inside
// vkUpdateDescriptorSets. These tests pin the bindings and push-constant sizes the C++
// writes for the passes whose layouts used to be written by hand (the sky bake).

#include "Renderer/SpirvReflect.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

using namespace bhr;

namespace {

std::filesystem::path ShaderPath(const char* rel)
{
    return std::filesystem::path(BHR_SHADER_DIR) / rel;
}

struct Expected
{
    const char* spv;
    std::vector<std::pair<uint32_t, VkDescriptorType>> set0;   // binding, type
    uint32_t pushBytes;                                         // sizeof the C++ push struct
};

void CheckShader(const Expected& e)
{
    const auto path = ShaderPath(e.spv);
    if (!std::filesystem::exists(path))
        GTEST_SKIP() << "not built: " << path.string();

    const ReflectedShader r = ReflectSpirvFile(path);
    EXPECT_EQ(r.stage, VK_SHADER_STAGE_COMPUTE_BIT) << e.spv;
    ASSERT_EQ(r.SetCount(), 1u) << e.spv;
    const auto& b = r.setBindings[0];
    ASSERT_EQ(b.size(), e.set0.size()) << e.spv;
    for (size_t i = 0; i < b.size(); ++i)
    {
        EXPECT_EQ(b[i].binding, e.set0[i].first) << e.spv << " binding " << i;
        EXPECT_EQ(b[i].descriptorType, e.set0[i].second) << e.spv << " binding " << i;
        EXPECT_EQ(b[i].descriptorCount, 1u) << e.spv << " binding " << i;
    }
    ASSERT_EQ(r.pushRanges.size(), 1u) << e.spv;
    EXPECT_EQ(r.pushRanges[0].offset, 0u) << e.spv;
    EXPECT_EQ(r.pushRanges[0].size, e.pushBytes) << e.spv;
}

} // namespace

TEST(ShaderReflection, SkyBackground)
{
    CheckShader({"FlatSpace/SkyBackground.spv", {{0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE}}, 8});
}

TEST(ShaderReflection, StarGen)
{
    // SkyRenderer writes the star buffer at binding 1 even with the catalog splat off.
    CheckShader({"FlatSpace/StarGen.spv",
                 {{0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE}, {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER}}, 16});
}

TEST(ShaderReflection, SkyPostProcess)
{
    CheckShader({"FlatSpace/SkyPostProcess.spv", {{0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE}}, 16});
}

TEST(ShaderReflection, EquirectToCube)
{
    // Texture2D + SamplerState at one binding merge into one combined image sampler.
    CheckShader({"FlatSpace/EquirectToCube.spv",
                 {{0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE}, {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER}}, 8});
}
