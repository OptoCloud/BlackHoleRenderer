#include "ParticleLab/ParticleVolumeRenderer.h"
#include "Renderer/ShaderModule.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace bhr::particlelab {
namespace {
struct alignas(16) GpuParams
{
    Mat4 inverseViewProjection;
    Vec4 camera,domain;
    glm::uvec4 counts;
    Vec4 medium,lighting,look;
    glm::uvec4 image,control;
    Vec4 background;
};
static_assert(sizeof(GpuParams)==208);

void Check(VkResult r,const char* what)
{ if (r!=VK_SUCCESS) throw std::runtime_error(what); }

VkPipeline Pipeline(VkDevice device,VkPipelineLayout layout,const char* path)
{
    ShaderModule shader; shader.LoadFromFile(device,path);
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.layout=layout;
    ci.stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.module=shader.GetModule(); ci.stage.pName="main";
    VkPipeline result=VK_NULL_HANDLE;
    const auto status=vkCreateComputePipelines(device,VK_NULL_HANDLE,1,&ci,nullptr,&result);
    shader.Destroy(device);
    Check(status,path); return result;
}

void ComputeBarrier(VkCommandBuffer cmd)
{
    VkMemoryBarrier2 b{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    b.srcStageMask=VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    b.srcAccessMask=VK_ACCESS_2_SHADER_WRITE_BIT;
    b.dstStageMask=VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    b.dstAccessMask=VK_ACCESS_2_SHADER_READ_BIT|VK_ACCESS_2_SHADER_WRITE_BIT;
    VkDependencyInfo d{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    d.memoryBarrierCount=1; d.pMemoryBarriers=&b;
    vkCmdPipelineBarrier2(cmd,&d);
}

bool SameViewAndMedium(const VolumeRenderParams& a,const VolumeRenderParams& b)
{
    return std::memcmp(&a.viewProj,&b.viewProj,sizeof(Mat4))==0 && a.camera==b.camera &&
        a.horizonRadius==b.horizonRadius && a.halfExtent==b.halfExtent &&
        a.particleMass==b.particleMass && a.extinction==b.extinction && a.emission==b.emission &&
        a.albedo==b.albedo && a.lightIntensity==b.lightIntensity && a.energyRange==b.energyRange &&
        a.gridSize==b.gridSize && a.resolutionDivisor==b.resolutionDivisor && a.bounces==b.bounces;
}
}

void ParticleVolumeRenderer::Init(VkDevice device,VkPhysicalDevice physicalDevice,VmaAllocator allocator)
{
    m_device=device; m_allocator=allocator;
    const std::array<VkDescriptorType, 6> types={VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};
    std::array<VkDescriptorSetLayoutBinding, 6> bindings{};
    for (uint32_t i=0;i<6;++i)
    { bindings[i].binding=i; bindings[i].descriptorCount=1; bindings[i].descriptorType=types[i]; bindings[i].stageFlags=VK_SHADER_STAGE_COMPUTE_BIT; }
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.bindingCount=6; li.pBindings=bindings.data();
    Check(vkCreateDescriptorSetLayout(device,&li,nullptr,&m_layout),"Particle volume descriptor layout");
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount=1; pl.pSetLayouts=&m_layout;
    Check(vkCreatePipelineLayout(device,&pl,nullptr,&m_pipelineLayout),"Particle volume pipeline layout");
    const std::array<const char*, 5> paths={"Shaders/ParticleLab/VolumeClear.spv","Shaders/ParticleLab/VolumeDeposit.spv",
        "Shaders/ParticleLab/VolumeResolve.spv","Shaders/ParticleLab/VolumeTrace.spv","Shaders/ParticleLab/VolumeComposite.spv"};
    for (int i=0;i<5;++i) m_pipelines[i]=Pipeline(device,m_pipelineLayout,paths[i]);
    const std::array<VkDescriptorPoolSize, 3> sizes={{{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,2*FRAMES_IN_FLIGHT},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,3*FRAMES_IN_FLIGHT},{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,FRAMES_IN_FLIGHT}}};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.maxSets=FRAMES_IN_FLIGHT; pi.poolSizeCount=3; pi.pPoolSizes=sizes.data();
    Check(vkCreateDescriptorPool(device,&pi,nullptr,&m_pool),"Particle volume descriptor pool");
    for (uint32_t i=0;i<FRAMES_IN_FLIGHT;++i)
    {
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool=m_pool; ai.descriptorSetCount=1; ai.pSetLayouts=&m_layout;
        Check(vkAllocateDescriptorSets(device,&ai,&m_sets[i]),"Particle volume descriptor set");
        m_uniforms[i].Create(allocator,sizeof(GpuParams),VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,VMA_MEMORY_USAGE_CPU_TO_GPU);
    }
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physicalDevice,&properties);
    if (properties.limits.timestampComputeAndGraphics)
    {
        m_timestampPeriod=properties.limits.timestampPeriod;
        VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qi.queryType=VK_QUERY_TYPE_TIMESTAMP; qi.queryCount=2*FRAMES_IN_FLIGHT;
        Check(vkCreateQueryPool(device,&qi,nullptr,&m_queries),"Particle volume timestamps");
    }
}

void ParticleVolumeRenderer::SetTarget(VkImageView target,uint32_t width,uint32_t height)
{
    m_target=target; m_width=width; m_height=height; m_havePrevious=false;
}

void ParticleVolumeRenderer::EnsureResources(uint32_t frame,uint32_t count,int gridSize,int divisor)
{
    if (m_capacity[frame]<std::max(count,1u))
    {
        m_particles[frame].Destroy(m_allocator);
        m_capacity[frame]=std::max(count+count/2,256u);
        m_particles[frame].Create(m_allocator,VkDeviceSize(m_capacity[frame])*sizeof(particle::VolumeParticle),
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,VMA_MEMORY_USAGE_CPU_TO_GPU);
    }
    const uint32_t cells=uint32_t(gridSize*gridSize*gridSize);
    if (m_gridCapacity[frame]<cells)
    {
        m_accum[frame].Destroy(m_allocator); m_grid[frame].Destroy(m_allocator);
        m_accum[frame].Create(m_allocator,VkDeviceSize(cells)*8,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,VMA_MEMORY_USAGE_GPU_ONLY);
        m_grid[frame].Create(m_allocator,VkDeviceSize(cells)*8,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,VMA_MEMORY_USAGE_GPU_ONLY);
        m_gridCapacity[frame]=cells;
    }
    const uint32_t tw=(m_width+divisor-1)/divisor, th=(m_height+divisor-1)/divisor;
    if (m_history.GetWidth()!=tw || m_history.GetHeight()!=th)
    {
        Check(vkDeviceWaitIdle(m_device),"Resize particle volume history");
        m_history.Destroy(m_allocator,m_device);
        m_history.Create(m_allocator,m_device,tw,th,VK_FORMAT_R16G16B16A16_SFLOAT,VK_IMAGE_USAGE_STORAGE_BIT);
        m_historyInitialized=false; m_havePrevious=false;
    }
}

void ParticleVolumeRenderer::Record(VkCommandBuffer cmd,uint32_t frame,const VolumeRenderSource& source,
                                    const VolumeRenderParams& params,bool sceneChanged)
{
    const int gridSize=std::clamp(params.gridSize,32,96), divisor=std::clamp(params.resolutionDivisor,1,4);
    EnsureResources(frame,source.count,gridSize,divisor);
    if (m_queries)
    {
        if (m_queryWritten[frame])
        {
            uint64_t ticks[2]{};
            if (vkGetQueryPoolResults(m_device,m_queries,frame*2,2,sizeof(ticks),ticks,sizeof(uint64_t),VK_QUERY_RESULT_64_BIT)==VK_SUCCESS)
                m_gpuMs=double(ticks[1]-ticks[0])*m_timestampPeriod*1e-6;
        }
        vkCmdResetQueryPool(cmd,m_queries,frame*2,2);
        vkCmdWriteTimestamp2(cmd,VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,m_queries,frame*2);
        m_queryWritten[frame]=true;
    }
    const bool reset=sceneChanged || !m_havePrevious || !SameViewAndMedium(params,m_previous);
    m_samples=reset?1u:std::min(m_samples+1,128u);
    m_previous=params; m_havePrevious=true;
    GpuParams gp{};
    gp.inverseViewProjection=glm::inverse(params.viewProj);
    gp.camera=Vec4(params.camera,params.horizonRadius);
    const float extent=std::max(params.halfExtent,params.horizonRadius*2.0f);
    gp.domain=Vec4(-extent,-extent,-extent,2.0f*extent/float(gridSize));
    gp.counts=glm::uvec4(gridSize,source.count,++m_frameNumber,std::clamp(params.bounces,0,2));
    // Fixed-point units: the whole snapshot's mass maps to 2^30, so no cell can overflow
    // and each particle keeps ~2^30/N units (no upper cap: tiny SPH masses must not round to 0).
    const double totalMass=double(std::max(source.count,1u))*std::max(double(params.particleMass),1e-30);
    const float scale=float(1073741824.0/totalMass);
    gp.medium=Vec4(std::max(params.extinction,0.0f),scale,std::max(params.energyRange,1e-6f),std::clamp(params.albedo,0.0f,1.0f));
    gp.lighting=Vec4(glm::normalize(Vec3(-0.5f,-0.4f,0.8f)),params.lightIntensity);
    gp.look=Vec4(params.emission,params.exposure,0,0);
    gp.image=glm::uvec4(m_width,m_height,m_history.GetWidth(),m_history.GetHeight());
    gp.control=glm::uvec4(reset?1u:0u,m_samples,params.denoise?1u:0u,0u);
    gp.background=Vec4(0.012f,0.016f,0.025f,0);
    std::memcpy(m_uniforms[frame].Map(m_allocator),&gp,sizeof(gp));
    m_uniforms[frame].Flush(m_allocator); m_uniforms[frame].Unmap(m_allocator);
    if (source.externalBuffer==VK_NULL_HANDLE && source.count>0 && source.cpuParticles)
    {
        std::memcpy(m_particles[frame].Map(m_allocator),source.cpuParticles,size_t(source.count)*sizeof(particle::VolumeParticle));
        m_particles[frame].Flush(m_allocator); m_particles[frame].Unmap(m_allocator);
    }
    const std::array<VkDescriptorBufferInfo, 4> buffers={{
        {source.externalBuffer?source.externalBuffer:m_particles[frame].GetBuffer(),0,VK_WHOLE_SIZE},
        {m_accum[frame].GetBuffer(),0,VK_WHOLE_SIZE},{m_grid[frame].GetBuffer(),0,VK_WHOLE_SIZE},
        {m_uniforms[frame].GetBuffer(),0,sizeof(gp)}}};
    const std::array<VkDescriptorImageInfo, 2> images={{{VK_NULL_HANDLE,m_target,VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE,m_history.GetView(),VK_IMAGE_LAYOUT_GENERAL}}};
    std::array<VkWriteDescriptorSet, 6> writes{};
    for (uint32_t i=0;i<6;++i)
    {
        writes[i].sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; writes[i].dstSet=m_sets[frame];
        writes[i].dstBinding=i; writes[i].descriptorCount=1;
        writes[i].descriptorType=i==0||i==5?VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:(i==4?VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        if (i==0 || i==5) writes[i].pImageInfo=&images[i==0?0:1];
        else writes[i].pBufferInfo=&buffers[i-1];
    }
    vkUpdateDescriptorSets(m_device,6,writes.data(),0,nullptr);
    VkImageMemoryBarrier2 ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    ib.image=m_history.GetImage();
    ib.oldLayout=m_historyInitialized?VK_IMAGE_LAYOUT_GENERAL:VK_IMAGE_LAYOUT_UNDEFINED;
    ib.newLayout=VK_IMAGE_LAYOUT_GENERAL;
    ib.srcStageMask=m_historyInitialized?VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT:VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
    ib.srcAccessMask=m_historyInitialized?(VK_ACCESS_2_SHADER_READ_BIT|VK_ACCESS_2_SHADER_WRITE_BIT):0;
    ib.dstStageMask=VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    ib.dstAccessMask=VK_ACCESS_2_SHADER_READ_BIT|VK_ACCESS_2_SHADER_WRITE_BIT;
    ib.srcQueueFamilyIndex=ib.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    ib.subresourceRange.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT; ib.subresourceRange.levelCount=1; ib.subresourceRange.layerCount=1;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO}; dependency.imageMemoryBarrierCount=1; dependency.pImageMemoryBarriers=&ib;
    vkCmdPipelineBarrier2(cmd,&dependency); m_historyInitialized=true;
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,m_pipelineLayout,0,1,&m_sets[frame],0,nullptr);
    const uint32_t groups=uint32_t(gridSize*gridSize*gridSize+63)/64;
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,m_pipelines[0]); vkCmdDispatch(cmd,groups,1,1); ComputeBarrier(cmd);
    if (source.count)
    { vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,m_pipelines[1]); vkCmdDispatch(cmd,(source.count+63)/64,1,1); ComputeBarrier(cmd); }
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,m_pipelines[2]); vkCmdDispatch(cmd,groups,1,1); ComputeBarrier(cmd);
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,m_pipelines[3]);
    vkCmdDispatch(cmd,(m_history.GetWidth()+7)/8,(m_history.GetHeight()+7)/8,1); ComputeBarrier(cmd);
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,m_pipelines[4]);
    vkCmdDispatch(cmd,(m_width+7)/8,(m_height+7)/8,1);
    if (m_queries) vkCmdWriteTimestamp2(cmd,VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,m_queries,frame*2+1);
}

void ParticleVolumeRenderer::Shutdown()
{
    if (!m_device) return;
    m_history.Destroy(m_allocator,m_device);
    for (uint32_t i=0;i<FRAMES_IN_FLIGHT;++i)
    { m_particles[i].Destroy(m_allocator); m_accum[i].Destroy(m_allocator); m_grid[i].Destroy(m_allocator); m_uniforms[i].Destroy(m_allocator); }
    for (auto p:m_pipelines) if (p) vkDestroyPipeline(m_device,p,nullptr);
    if (m_queries) vkDestroyQueryPool(m_device,m_queries,nullptr);
    if (m_pool) vkDestroyDescriptorPool(m_device,m_pool,nullptr);
    if (m_pipelineLayout) vkDestroyPipelineLayout(m_device,m_pipelineLayout,nullptr);
    if (m_layout) vkDestroyDescriptorSetLayout(m_device,m_layout,nullptr);
    m_device=VK_NULL_HANDLE;
}
} // namespace bhr::particlelab
