#include "ShaderModule.h"
#include "Utils/FileIO.h"
#include "Utils/Log.h"

#include <stdexcept>

namespace bhr {

void ShaderModule::LoadFromFile(VkDevice device, const std::filesystem::path& spirvPath)
{
    auto code = ReadBinaryFile(spirvPath);

    VkShaderModuleCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    info.codeSize = code.size();
    info.pCode = reinterpret_cast<const uint32_t*>(code.data());

    VkShaderModule module = VK_NULL_HANDLE;
    if (vkCreateShaderModule(device, &info, nullptr, &module) != VK_SUCCESS)
        throw std::runtime_error("Failed to create shader module: " + spirvPath.string());
    m_module = MakeDeviceUnique<&vkDestroyShaderModule>(device, module);

    LOG_DEBUG("Loaded shader: {}", spirvPath.string());
}

} // namespace bhr
