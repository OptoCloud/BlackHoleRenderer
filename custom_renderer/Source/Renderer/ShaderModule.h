#pragma once

#include <vulkan/vulkan.h>
#include <filesystem>

namespace bhr {

class ShaderModule
{
public:
    ShaderModule() = default;
    ~ShaderModule() = default;

    void LoadFromFile(VkDevice device, const std::filesystem::path& spirvPath);
    void Destroy(VkDevice device);

    VkShaderModule GetModule() const { return m_module; }

private:
    VkShaderModule m_module = VK_NULL_HANDLE;
};

} // namespace bhr
