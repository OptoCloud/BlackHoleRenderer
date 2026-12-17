#include "PipelineCache.h"

#include "Utils/FileIO.h"
#include "Utils/Log.h"
#include "Renderer/VkCheck.h"

#include <stdexcept>
#include <vector>

namespace bhr {

PipelineCache::PipelineCache() = default;
PipelineCache::~PipelineCache() = default;

void PipelineCache::Init(VkDevice device, const std::filesystem::path& cachePath)
{
    m_path = cachePath;

    std::vector<uint8_t> diskBytes;
    if (!m_path.empty())
    {
        diskBytes = TryReadBinaryFile(m_path);
        if (!diskBytes.empty())
            LOG_INFO("PipelineCache: loaded {} bytes from {}", diskBytes.size(), m_path.string());
    }

    VkPipelineCacheCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    info.initialDataSize = diskBytes.size();
    info.pInitialData    = diskBytes.empty() ? nullptr : diskBytes.data();

    VkResult r = vkCreatePipelineCache(device, &info, nullptr, &m_cache);
    if (r != VK_SUCCESS)
    {
        // The driver rejected the on-disk data (header validation) - retry
        // with an empty cache so we don't crash the app.
        LOG_WARN("PipelineCache: vkCreatePipelineCache with disk data returned {} - retrying empty", VkResultName(r));
        info.initialDataSize = 0;
        info.pInitialData    = nullptr;
        VK_CHECK(vkCreatePipelineCache(device, &info, nullptr, &m_cache));
    }
}

void PipelineCache::Shutdown(VkDevice device)
{
    if (m_cache == VK_NULL_HANDLE)
        return;

    // Pull the cache back out and write it to disk for the next run.
    if (!m_path.empty())
    {
        size_t size = 0;
        if (vkGetPipelineCacheData(device, m_cache, &size, nullptr) == VK_SUCCESS && size > 0)
        {
            std::vector<uint8_t> bytes(size);
            if (vkGetPipelineCacheData(device, m_cache, &size, bytes.data()) == VK_SUCCESS)
            {
                try
                {
                    WriteBinaryFile(m_path, bytes.data(), size);
                    LOG_INFO("PipelineCache: wrote {} bytes to {}", size, m_path.string());
                }
                catch (const std::exception& e)
                {
                    LOG_WARN("PipelineCache: failed to write {}: {}", m_path.string(), e.what());
                }
            }
        }
    }

    vkDestroyPipelineCache(device, m_cache, nullptr);
    m_cache = VK_NULL_HANDLE;
}

VkPipeline PipelineCache::CreateComputePipeline(VkDevice device, VkShaderModule shader,
                                                 VkPipelineLayout layout)
{
    VkPipelineShaderStageCreateInfo stageInfo{};
    stageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stageInfo.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    stageInfo.module = shader;
    stageInfo.pName = "main";

    VkComputePipelineCreateInfo pipeInfo{};
    pipeInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    pipeInfo.stage = stageInfo;
    pipeInfo.layout = layout;

    VkPipeline pipeline;
    VK_CHECK(vkCreateComputePipelines(device, m_cache, 1, &pipeInfo, nullptr, &pipeline));
    return pipeline;
}

} // namespace bhr
