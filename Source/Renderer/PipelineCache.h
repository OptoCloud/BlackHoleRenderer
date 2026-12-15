#pragma once

#include <filesystem>
#include <vulkan/vulkan.h>

namespace bhr {

// --------------------------------------------------------------------------
// PipelineCache — wraps VkPipelineCache with disk persistence.
//
// On Init(), tries to load an existing cache file from the given path. If
// the file exists and the driver's own header validation passes, the cache
// is seeded with its contents. Otherwise a fresh empty cache is created.
//
// On Shutdown(), the current cache state is pulled back with
// vkGetPipelineCacheData and written to the same path. Next run starts
// with a warm cache.
// --------------------------------------------------------------------------
class PipelineCache
{
public:
    PipelineCache();
    ~PipelineCache();

    // cachePath is optional — pass an empty path to skip disk persistence.
    void Init(VkDevice device, const std::filesystem::path& cachePath = {});
    void Shutdown(VkDevice device);

    VkPipeline CreateComputePipeline(VkDevice device, VkShaderModule shader,
                                      VkPipelineLayout layout);

    PipelineCache(const PipelineCache&) = delete;
    PipelineCache& operator=(const PipelineCache&) = delete;

private:
    VkPipelineCache       m_cache = VK_NULL_HANDLE;
    std::filesystem::path m_path;
};

} // namespace bhr
