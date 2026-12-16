#pragma once

#include "Renderer/VkUnique.h"

#include <vulkan/vulkan.h>
#include <filesystem>

namespace bhr {

// A VkShaderModule loaded from a .spv file. Move-only; released by Destroy, by a
// move-assignment over it or by its destructor (a module only lives while pipelines are
// built from it, so its device always outlives it).
class ShaderModule
{
public:
    void LoadFromFile(VkDevice device, const std::filesystem::path& spirvPath);
    void Destroy(VkDevice /*device: the one it was loaded on*/) { m_module.reset(); }

    VkShaderModule GetModule() const { return m_module.get(); }

private:
    UniqueShaderModule m_module;
};

} // namespace bhr
