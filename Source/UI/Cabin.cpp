#include "Cabin.h"
#include "CabinMesh.h"
#include "Renderer/Renderer.h"
#include "Renderer/ShaderModule.h"
#include "Renderer/VkCheck.h"

#include <array>
#include <cstring>

namespace bhr {
namespace {
constexpr auto depthFormat = VK_FORMAT_D32_SFLOAT;
constexpr auto stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr uint32_t pushSize = 3*sizeof(Vec4);
static_assert(offsetof(CabinPose,light)==2*sizeof(Vec4));
}

Cabin::~Cabin()
{
    m_vertices.reset();
    m_depth.reset();
}

void Cabin::Init(Renderer& renderer)
{
    const auto device = renderer.GetDevice();
    const auto format = renderer.GetUiFormat();
    const auto allocator = renderer.GetAllocator();
    const auto mesh = BuildCabinMesh();
    m_count = static_cast<uint32_t>(mesh.size());
    const size_t bytes = mesh.size()*sizeof(CabinVertex);
    m_vertices.Create(allocator,bytes,VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,VMA_MEMORY_USAGE_CPU_TO_GPU);
    std::memcpy(m_vertices.Map(allocator),mesh.data(),bytes);
    m_vertices.Unmap(allocator);

    ShaderModule vert,frag;
    vert.LoadFromFile(device,"Shaders/Composite/Cabin.vert.spv");
    frag.LoadFromFile(device,"Shaders/Composite/Cabin.frag.spv");
    VkPushConstantRange range{stages,0,pushSize};
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.pushConstantRangeCount=1;
    layoutInfo.pPushConstantRanges=&range;
    VkPipelineLayout layout{};
    VK_CHECK(vkCreatePipelineLayout(device,&layoutInfo,nullptr,&layout));
    m_layout = MakeDeviceUnique<&vkDestroyPipelineLayout>(device,layout);

    std::array<VkPipelineShaderStageCreateInfo,2> shaders{};
    for (int i=0;i<2;++i)
    {
        shaders[i].sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        shaders[i].stage=i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
        shaders[i].module=i ? frag.GetModule() : vert.GetModule();
        shaders[i].pName="main";
    }
    const VkVertexInputBindingDescription binding{0,sizeof(CabinVertex),VK_VERTEX_INPUT_RATE_VERTEX};
    const std::array<VkVertexInputAttributeDescription,3> attributes{{
        {0,0,VK_FORMAT_R32G32B32_SFLOAT,offsetof(CabinVertex,position)},
        {1,0,VK_FORMAT_R32G32B32_SFLOAT,offsetof(CabinVertex,normal)},
        {2,0,VK_FORMAT_R32G32B32A32_SFLOAT,offsetof(CabinVertex,finish)}}};
    VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    input.vertexBindingDescriptionCount=1;
    input.pVertexBindingDescriptions=&binding;
    input.vertexAttributeDescriptionCount=3;
    input.pVertexAttributeDescriptions=attributes.data();
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount=viewport.scissorCount=1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.lineWidth=1;
    VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    samples.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth.depthTestEnable=depth.depthWriteEnable=VK_TRUE;
    depth.depthCompareOp=VK_COMPARE_OP_LESS;
    VkPipelineColorBlendAttachmentState color{};
    color.colorWriteMask=0xf;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount=1;
    blend.pAttachments=&color;
    const std::array dynamic{VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dyn.dynamicStateCount=2;
    dyn.pDynamicStates=dynamic.data();
    VkPipelineRenderingCreateInfo render{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    render.colorAttachmentCount=1;
    render.pColorAttachmentFormats=&format;
    render.depthAttachmentFormat=depthFormat;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.pNext=&render;
    info.stageCount=2;
    info.pStages=shaders.data();
    info.pVertexInputState=&input;
    info.pInputAssemblyState=&assembly;
    info.pViewportState=&viewport;
    info.pRasterizationState=&raster;
    info.pMultisampleState=&samples;
    info.pDepthStencilState=&depth;
    info.pColorBlendState=&blend;
    info.pDynamicState=&dyn;
    info.layout=layout;
    VkPipeline pipeline{};
    VK_CHECK(vkCreateGraphicsPipelines(device,VK_NULL_HANDLE,1,&info,nullptr,&pipeline));
    m_pipeline=MakeDeviceUnique<&vkDestroyPipeline>(device,pipeline);
}

void Cabin::Draw(Renderer& renderer,const CabinPose& pose)
{
    if (!pose.visible) return;
    if (!m_pipeline) Init(renderer);
    auto cmd=renderer.GetCurrentCmd();
    const auto extent=renderer.GetSwapchainExtent();
    if (extent.width!=m_depth.GetWidth() || extent.height!=m_depth.GetHeight())
    {
        // Swapchain recreation already waits for outstanding frames.
        m_depth.reset();
        m_depth.Create(renderer.GetAllocator(),renderer.GetDevice(),extent.width,extent.height,
                       depthFormat,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
    }
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    barrier.image=m_depth.GetImage();
    barrier.subresourceRange={VK_IMAGE_ASPECT_DEPTH_BIT,0,1,0,1};
    barrier.dstAccessMask=VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    constexpr auto tests=VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    vkCmdPipelineBarrier(cmd,tests,tests,0,0,nullptr,0,nullptr,1,&barrier);
    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    color.imageView=renderer.GetCurrentImageView();
    color.imageLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp=VK_ATTACHMENT_LOAD_OP_LOAD;
    color.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageView=m_depth.GetView();
    depth.imageLayout=barrier.newLayout;
    depth.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth.clearValue.depthStencil.depth=1;
    VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
    info.renderArea.extent=extent;
    info.layerCount=info.colorAttachmentCount=1;
    info.pColorAttachments=&color;
    info.pDepthAttachment=&depth;
    vkCmdBeginRendering(cmd,&info);
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,m_pipeline.get());
    VkViewport viewport{0,0,float(extent.width),float(extent.height),0,1};
    vkCmdSetViewport(cmd,0,1,&viewport);
    vkCmdSetScissor(cmd,0,1,&info.renderArea);
    vkCmdPushConstants(cmd,m_layout.get(),stages,0,pushSize,&pose);
    VkBuffer buffer=m_vertices.GetBuffer();
    VkDeviceSize offset=0;
    vkCmdBindVertexBuffers(cmd,0,1,&buffer,&offset);
    vkCmdDraw(cmd,m_count,1,0,0);
    vkCmdEndRendering(cmd);
    VkMemoryBarrier ui{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    ui.srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    ui.dstAccessMask=VK_ACCESS_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,0,1,&ui,0,nullptr,0,nullptr);
}

} // namespace bhr
