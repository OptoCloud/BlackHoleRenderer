#include "Tools/TerrainRaster.h"
#include "Tools/PreviewParallel.h"
#include "Tools/TreeForm.h"
#include "Universe/Perlin.h"
#include "Utils/FileIO.h"
#include <vulkan/vulkan.hpp>
#include <fmt/format.h>
#include <cstring>

namespace bhr::preview {

struct TerrainRaster::Impl
{
    struct Buffer
    {
        vk::UniqueDeviceMemory memory;
        vk::UniqueBuffer handle;
        size_t capacity=0;
    };
    struct Target
    {
        vk::UniqueDeviceMemory memory;
        vk::UniqueImage image;
        vk::UniqueImageView view;
        vk::ImageSubresourceRange range;
    };
    vk::UniqueInstance instance;
    vk::PhysicalDevice physical;
    vk::UniqueDevice device;
    vk::Queue queue;
    vk::UniqueCommandPool pool;
    vk::CommandBuffer cmd;
    vk::UniqueFence fence;
    vk::UniquePipelineLayout layout;
    vk::UniqueDescriptorSetLayout descriptors;
    vk::UniqueDescriptorPool descriptorPool;
    vk::DescriptorSet maskSet;
    vk::UniquePipeline pipeline,grove,crown,tree,canopy;
    Target shadow,nearShadow;
    Buffer quads,spheres,masks,lightOutput,casters,lattice;
    const glm::vec4* lightData=nullptr;
    static constexpr vk::Extent2D shadowExtent{shadowSize,shadowSize};
    static constexpr vk::Extent2D nearExtent{2048,2048};
    vk::UniqueDescriptorSetLayout resolveDescriptors;
    vk::UniquePipelineLayout resolveLayout;
    vk::UniquePipeline resolve;
    vk::DescriptorSet resolveSet;
    static constexpr auto single=vk::Format::eR32Sfloat;
    vk::Extent2D size;
    Target colour,depth;
    Buffer vertices,indices,output;
    uint32_t columns=0,rows=0;
    bool wraps=false;
    static constexpr auto rgba=vk::Format::eR32G32B32A32Sfloat;
    static constexpr auto z32=vk::Format::eD32Sfloat;

    Impl(uint32_t w,const std::filesystem::path& shaders) : size(w,w*9/16)
    {
        vk::ApplicationInfo app("PlanetPreview",1,nullptr,0,VK_API_VERSION_1_3);
        instance=vk::createInstanceUnique(vk::InstanceCreateInfo({},&app));
        uint32_t family=0;
        for (auto gpu : instance->enumeratePhysicalDevices())
        {
            const auto props=gpu.getProperties();
            if (props.apiVersion<VK_API_VERSION_1_3 ||
                props.limits.maxStorageBufferRange<Pixels()*sizeof(glm::vec4)) continue;
            const auto features=gpu.getFeatures2<vk::PhysicalDeviceFeatures2,vk::PhysicalDeviceVulkan13Features>();
            const auto& caps=features.get<vk::PhysicalDeviceVulkan13Features>();
            if (!caps.dynamicRendering || !caps.shaderDemoteToHelperInvocation || !caps.maintenance4) continue;
            if (!(gpu.getFormatProperties(single).optimalTilingFeatures & vk::FormatFeatureFlagBits::eColorAttachmentBlend)) continue;
            const auto families=gpu.getQueueFamilyProperties();
            for (uint32_t i=0;i<families.size();++i)
                if ((families[i].queueFlags & vk::QueueFlagBits::eGraphics) && (families[i].queueFlags & vk::QueueFlagBits::eCompute))
                {
                    physical=gpu;
                    family=i;
                    break;
                }
            if (physical==gpu && props.deviceType==vk::PhysicalDeviceType::eDiscreteGpu) break;
        }
        if (!physical) throw std::runtime_error("No Vulkan 1.3 graphics queue with dynamic rendering");
        const float priority=1;
        vk::DeviceQueueCreateInfo q({},family,1,&priority);
        vk::PhysicalDeviceVulkan13Features features;
        features.dynamicRendering=true;
        features.shaderDemoteToHelperInvocation=true;
        features.maintenance4=true;
        vk::DeviceCreateInfo info({},1,&q);
        info.pNext=&features;
        device=physical.createDeviceUnique(info);
        queue=device->getQueue(family,0);
        pool=device->createCommandPoolUnique({{},family});
        cmd=device->allocateCommandBuffers({*pool,vk::CommandBufferLevel::ePrimary,1}).front();
        fence=device->createFenceUnique({});
        InitLayout();
        InitResolve(shaders);
        pipeline=BuildPipeline(shaders,"Terrain",size);
        tree=BuildPipeline(shaders,"Tree",size);
        grove=BuildPipeline(shaders,"Grove",size);
        canopy=BuildPipeline(shaders,"Canopy",nearExtent);
        crown=BuildPipeline(shaders,"Crown",shadowExtent);
        InitTarget(colour,size,rgba,vk::ImageAspectFlagBits::eColor,vk::ImageUsageFlagBits::eColorAttachment);
        InitTarget(depth,size,z32,vk::ImageAspectFlagBits::eDepth,vk::ImageUsageFlagBits::eDepthStencilAttachment|vk::ImageUsageFlagBits::eSampled);
        Reserve(output,Pixels()*5*sizeof(float),vk::BufferUsageFlagBits::eTransferDst);
        fmt::print("Flight GPU {}\n",physical.getProperties().deviceName.data());
    }

    size_t Pixels() const { return size_t(size.width)*size.height; }

    vk::UniqueDeviceMemory Allocate(vk::MemoryRequirements req,vk::MemoryPropertyFlags flags,bool readback=false)
    {
        const auto props=physical.getMemoryProperties();
        // Avoid reading a write-combined upload heap on discrete GPUs.
        if (readback)
        {
            const auto cached=flags|vk::MemoryPropertyFlagBits::eHostCached;
            for (uint32_t i=0;i<props.memoryTypeCount;++i)
                if ((req.memoryTypeBits & (1u<<i)) && (props.memoryTypes[i].propertyFlags&cached)==cached)
                    return device->allocateMemoryUnique({req.size,i});
        }
        for (uint32_t i=0;i<props.memoryTypeCount;++i)
            if ((req.memoryTypeBits & (1u<<i)) && (props.memoryTypes[i].propertyFlags&flags)==flags)
                return device->allocateMemoryUnique({req.size,i});
        throw std::runtime_error("No matching Vulkan memory type");
    }

    void InitTarget(Target& t,vk::Extent2D dims,vk::Format format,vk::ImageAspectFlags aspect,vk::ImageUsageFlags usage)
    {
        t.image=device->createImageUnique({{},vk::ImageType::e2D,format,{dims.width,dims.height,1},
            1,1,vk::SampleCountFlagBits::e1,vk::ImageTiling::eOptimal,usage|vk::ImageUsageFlagBits::eTransferSrc});
        t.memory=Allocate(device->getImageMemoryRequirements(*t.image),vk::MemoryPropertyFlagBits::eDeviceLocal);
        device->bindImageMemory(*t.image,*t.memory,0);
        t.range=vk::ImageSubresourceRange(aspect,0,1,0,1);
        t.view=device->createImageViewUnique({{},*t.image,vk::ImageViewType::e2D,format,{},t.range});
    }

    void Reserve(Buffer& b,size_t bytes,vk::BufferUsageFlags usage)
    {
        if (bytes<=b.capacity) return;
        b.handle=device->createBufferUnique({{},bytes,usage});
        b.memory=Allocate(device->getBufferMemoryRequirements(*b.handle),
            vk::MemoryPropertyFlagBits::eHostVisible|vk::MemoryPropertyFlagBits::eHostCoherent,&b==&output || &b==&lightOutput);
        device->bindBufferMemory(*b.handle,*b.memory,0);
        b.capacity=bytes;
    }

    ~Impl()
    {
        if (lightData) device->unmapMemory(*lightOutput.memory);
    }

    void InitLayout()
    {
        constexpr auto stages=vk::ShaderStageFlagBits::eVertex|vk::ShaderStageFlagBits::eFragment;
        const vk::PushConstantRange range(stages,0,sizeof(Params));
        const auto storage=vk::DescriptorType::eStorageBuffer;
        const vk::DescriptorSetLayoutBinding binding(0,storage,1,vk::ShaderStageFlagBits::eFragment);
        descriptors=device->createDescriptorSetLayoutUnique({{},binding});
        layout=device->createPipelineLayoutUnique({{},*descriptors,range});
        const std::array sizes{vk::DescriptorPoolSize(storage,3),vk::DescriptorPoolSize(vk::DescriptorType::eSampledImage,3)};
        descriptorPool=device->createDescriptorPoolUnique({{},2,sizes});
        maskSet=device->allocateDescriptorSets({*descriptorPool,*descriptors}).front();
        constexpr size_t bytes=16*32*32*sizeof(float);
        Reserve(masks,bytes,vk::BufferUsageFlagBits::eStorageBuffer);
        auto* data=static_cast<float*>(device->mapMemory(*masks.memory,0,bytes));
        for (unsigned k=0;k<16;++k)
            for (int y=0;y<32;++y)
                for (int x=0;x<32;++x)
                    *data++=TreeForm::Mask((x+0.5)/16-1,(y+0.5)/16-1,k);
        device->unmapMemory(*masks.memory);
        const vk::DescriptorBufferInfo buffer(*masks.handle,0,bytes);
        const vk::WriteDescriptorSet write(maskSet,0,0,1,storage,nullptr,&buffer);
        device->updateDescriptorSets(write,nullptr);
    }

    vk::UniquePipeline BuildPipeline(const std::filesystem::path& shaders,std::string name,vk::Extent2D dims)
    {
        auto shader=[&](const std::string& path) {
            const auto code=ReadBinaryFile(shaders/path);
            return device->createShaderModuleUnique({{},code.size(),reinterpret_cast<const uint32_t*>(code.data())});
        };
        auto vs=shader(name+".vert.spv");
        auto fs=shader(name+".frag.spv");
        const std::array stages{
            vk::PipelineShaderStageCreateInfo({},vk::ShaderStageFlagBits::eVertex,*vs,"main"),
            vk::PipelineShaderStageCreateInfo({},vk::ShaderStageFlagBits::eFragment,*fs,"main")};
        const bool terrain=name=="Terrain",light=name=="Crown" || name=="Canopy";
        const uint32_t stride=terrain ? sizeof(Vertex) : name=="Crown" ? sizeof(glm::vec4) : sizeof(Quad);
        const vk::VertexInputBindingDescription binding(0,stride,
            terrain ? vk::VertexInputRate::eVertex : vk::VertexInputRate::eInstance);
        static_assert(offsetof(Vertex,water)==offsetof(Vertex,rgb)+12 && sizeof(Quad)==48);
        const std::array attrs{
            vk::VertexInputAttributeDescription(0,0,terrain ? vk::Format::eR32G32B32Sfloat : rgba,0),
            vk::VertexInputAttributeDescription(1,0,rgba,terrain ? uint32_t(offsetof(Vertex,rgb)) : 16u),
            vk::VertexInputAttributeDescription(2,0,rgba,32)};
        vk::PipelineVertexInputStateCreateInfo inputs({},1,&binding,terrain ? 2 : name=="Crown" ? 1 : 3,attrs.data());
        vk::PipelineInputAssemblyStateCreateInfo assembly({},vk::PrimitiveTopology::eTriangleStrip,terrain);
        vk::Viewport viewport(0,0,float(dims.width),float(dims.height),0,1);
        vk::Rect2D rect({0,0},dims);
        vk::PipelineViewportStateCreateInfo view({},viewport,rect);
        vk::PipelineRasterizationStateCreateInfo raster;
        raster.lineWidth=1;
        vk::PipelineMultisampleStateCreateInfo samples;
        vk::PipelineDepthStencilStateCreateInfo z({},true,true,vk::CompareOp::eGreater);
        vk::PipelineColorBlendAttachmentState attachment;
        attachment.colorWriteMask=vk::ColorComponentFlags(15);
        if (light)
        {
            z.depthTestEnable=z.depthWriteEnable=false;
            attachment.blendEnable=true;
            attachment.colorBlendOp=vk::BlendOp::eMax;
        }
        vk::PipelineColorBlendStateCreateInfo blend({},false,vk::LogicOp::eCopy,attachment);
        vk::PipelineRenderingCreateInfo formats(0,1,light ? &single : &rgba,light ? vk::Format::eUndefined : z32);
        vk::GraphicsPipelineCreateInfo info({},stages,&inputs,&assembly,nullptr,&view,&raster,&samples,&z,&blend);
        info.layout=*layout;
        info.pNext=&formats;
        return device->createGraphicsPipelineUnique({},info).value;
    }

    // Restart once per ring. Preserve the CPU diagonal, including the seam.
    uint32_t Mesh(std::span<const Vertex> mesh,uint32_t cols,bool closed)
    {
        Reserve(vertices,mesh.size_bytes(),vk::BufferUsageFlagBits::eVertexBuffer);
        std::memcpy(device->mapMemory(*vertices.memory,0,mesh.size_bytes()),mesh.data(),mesh.size_bytes());
        device->unmapMemory(*vertices.memory);
        const uint32_t rings=uint32_t(mesh.size()/cols);
        const uint32_t count=(rings-1)*(2*(cols+uint32_t(closed))+1);
        if (cols==columns && closed==wraps && rings<=rows) return count;
        Reserve(indices,count*4,vk::BufferUsageFlagBits::eIndexBuffer);
        auto* dst=static_cast<uint32_t*>(device->mapMemory(*indices.memory,0,count*4));
        for (uint32_t j=1;j<rings;++j)
        {
            for (uint32_t i=0;i<cols+uint32_t(closed);++i)
            {
                const auto k=j*cols+(i==cols ? 0 : i);
                *dst++=k;
                *dst++=k-cols;
            }
            *dst++=UINT32_MAX;
        }
        device->unmapMemory(*indices.memory);
        columns=cols;
        rows=rings;
        wraps=closed;
        return count;
    }

    void InitResolve(const std::filesystem::path& shaders)
    {
        const auto compute=vk::ShaderStageFlagBits::eCompute;
        const auto sampled=vk::DescriptorType::eSampledImage;
        const std::array bindings{
            vk::DescriptorSetLayoutBinding(0,sampled,1,compute),
            vk::DescriptorSetLayoutBinding(1,sampled,1,compute),
            vk::DescriptorSetLayoutBinding(2,vk::DescriptorType::eStorageBuffer,1,compute),
            vk::DescriptorSetLayoutBinding(3,sampled,1,compute),
            vk::DescriptorSetLayoutBinding(4,vk::DescriptorType::eStorageBuffer,1,compute)};
        resolveDescriptors=device->createDescriptorSetLayoutUnique({{},bindings});
        resolveSet=device->allocateDescriptorSets({*descriptorPool,*resolveDescriptors}).front();
        const vk::PushConstantRange range(compute,0,sizeof(Params));
        resolveLayout=device->createPipelineLayoutUnique({{},*resolveDescriptors,range});
        const auto code=ReadBinaryFile(shaders/"CrownResolve.spv");
        auto module=device->createShaderModuleUnique({{},code.size(),reinterpret_cast<const uint32_t*>(code.data())});
        resolve=device->createComputePipelineUnique({},{{},{ {},compute,*module,"main"},*resolveLayout}).value;
    }

    void Resolve(const Params& params,bool local)
    {
        using Stage=vk::PipelineStageFlagBits;
        using Access=vk::AccessFlagBits;
        using Layout=vk::ImageLayout;
        auto read=[&](Target& t,Layout before) {
            const vk::ImageMemoryBarrier barrier(Access::eMemoryWrite,Access::eShaderRead,before,
                Layout::eShaderReadOnlyOptimal,VK_QUEUE_FAMILY_IGNORED,VK_QUEUE_FAMILY_IGNORED,*t.image,t.range);
            cmd.pipelineBarrier(Stage::eAllGraphics,Stage::eComputeShader,{},nullptr,nullptr,barrier);
        };
        read(depth,Layout::eDepthStencilAttachmentOptimal);
        read(shadow,local ? Layout::eColorAttachmentOptimal : Layout::eUndefined);
        read(nearShadow,local ? Layout::eColorAttachmentOptimal : Layout::eUndefined);
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute,*resolve);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute,*resolveLayout,0,resolveSet,nullptr);
        cmd.pushConstants(*resolveLayout,vk::ShaderStageFlagBits::eCompute,0,sizeof(Params),&params);
        cmd.dispatch((size.width+7)/8,(size.height+7)/8,1);
    }

    struct Counts { uint32_t cards=0,wood=0,sprigs=0; };

    Counts Upload(const TerrainRaster& frame)
    {
        if (!lightData)
        {
            InitTarget(shadow,shadowExtent,single,vk::ImageAspectFlagBits::eColor,
                       vk::ImageUsageFlagBits::eColorAttachment|vk::ImageUsageFlagBits::eSampled);
            InitTarget(nearShadow,nearExtent,single,vk::ImageAspectFlagBits::eColor,
                       vk::ImageUsageFlagBits::eColorAttachment|vk::ImageUsageFlagBits::eSampled);
            const auto& tables=universe::PerlinTables();
            const auto tableBytes=tables.gradient.size()*sizeof(glm::vec4);
            Reserve(lattice,tableBytes,vk::BufferUsageFlagBits::eStorageBuffer);
            auto* data=static_cast<glm::vec4*>(device->mapMemory(*lattice.memory,0,tableBytes));
            for (size_t i=0;i<tables.gradient.size();++i)
                data[i]=glm::vec4(tables.gradient[i],tables.hash[i]);
            device->unmapMemory(*lattice.memory);
            const size_t bytes=Pixels()*sizeof(glm::vec4);
            Reserve(lightOutput,bytes,vk::BufferUsageFlagBits::eStorageBuffer);
            lightData=static_cast<const glm::vec4*>(device->mapMemory(*lightOutput.memory,0,bytes));
            const auto read=vk::ImageLayout::eShaderReadOnlyOptimal;
            const vk::DescriptorImageInfo camera({},*depth.view,read),light({},*shadow.view,read);
            const vk::DescriptorImageInfo nearby({},*nearShadow.view,read);
            const vk::DescriptorBufferInfo table(*lattice.handle,0,tableBytes);
            const vk::DescriptorBufferInfo buffer(*lightOutput.handle,0,bytes);
            const auto sampled=vk::DescriptorType::eSampledImage;
            const std::array writes{
                vk::WriteDescriptorSet(resolveSet,0,0,1,sampled,&camera),
                vk::WriteDescriptorSet(resolveSet,1,0,1,sampled,&light),
                vk::WriteDescriptorSet(resolveSet,2,0,1,vk::DescriptorType::eStorageBuffer,nullptr,&buffer),
                vk::WriteDescriptorSet(resolveSet,3,0,1,sampled,&nearby),
                vk::WriteDescriptorSet(resolveSet,4,0,1,vk::DescriptorType::eStorageBuffer,nullptr,&table)};
            device->updateDescriptorSets(writes,nullptr);
        }
        if (!frame.crowns.empty())
        {
            const auto bytes=frame.crowns.size()*sizeof(glm::vec4);
            Reserve(spheres,bytes,vk::BufferUsageFlagBits::eVertexBuffer);
            std::memcpy(device->mapMemory(*spheres.memory,0,bytes),frame.crowns.data(),bytes);
            device->unmapMemory(*spheres.memory);
        }
        if (!frame.casters.empty())
        {
            const auto bytes=frame.casters.size()*sizeof(Quad);
            Reserve(casters,bytes+bytes/4,vk::BufferUsageFlagBits::eVertexBuffer);
            std::memcpy(device->mapMemory(*casters.memory,0,bytes),frame.casters.data(),bytes);
            device->unmapMemory(*casters.memory);
        }
        Counts n;
        for (const auto& batch : frame.batches)
        {
            n.cards+=uint32_t(batch.cards.size());
            n.wood+=uint32_t(batch.wood.size());
            n.sprigs+=uint32_t(batch.sprigs.size());
        }
        const size_t count=size_t(n.cards)+n.wood+n.sprigs;
        if (!count) return n;
        const auto bytes=count*sizeof(Quad);
        Reserve(quads,bytes+bytes/4,vk::BufferUsageFlagBits::eVertexBuffer);
        auto* dst=static_cast<Quad*>(device->mapMemory(*quads.memory,0,bytes));
        auto append=[&](const std::vector<Quad>& items) {
            if (items.empty()) return;
            std::memcpy(dst,items.data(),items.size()*sizeof(Quad));
            dst+=items.size();
        };
        for (const auto& batch : frame.batches) append(batch.cards);
        for (const auto& batch : frame.batches) append(batch.wood);
        for (const auto& batch : frame.batches) append(batch.sprigs);
        device->unmapMemory(*quads.memory);
        return n;
    }

    void Run(uint32_t count,TerrainRaster& frame,bool local)
    {
        using Layout=vk::ImageLayout;
        using Stage=vk::PipelineStageFlagBits;
        using Access=vk::AccessFlagBits;
        const auto instances=Upload(frame);
        frame.lighting=std::span<const glm::vec4>(lightData,Pixels());
        device->resetCommandPool(*pool);
        cmd.begin(vk::CommandBufferBeginInfo(vk::CommandBufferUsageFlagBits::eOneTimeSubmit));
        auto target=[&](Target& t,Layout layout,vk::ClearValue clear) {
            const bool isDepth=&t==&depth;
            const auto write=isDepth ? Access::eDepthStencilAttachmentWrite : Access::eColorAttachmentWrite;
            vk::ImageMemoryBarrier barrier({},write,Layout::eUndefined,layout,
                VK_QUEUE_FAMILY_IGNORED,VK_QUEUE_FAMILY_IGNORED,*t.image,t.range);
            cmd.pipelineBarrier(Stage::eTopOfPipe,Stage::eAllGraphics,{},nullptr,nullptr,barrier);
            return vk::RenderingAttachmentInfo(*t.view,layout,{},nullptr,Layout::eUndefined,
                vk::AttachmentLoadOp::eClear,vk::AttachmentStoreOp::eStore,clear);
        };
        auto paint=target(colour,Layout::eColorAttachmentOptimal,vk::ClearColorValue(std::array{0.f,0.f,0.f,-1.f}));
        auto z=target(depth,Layout::eDepthStencilAttachmentOptimal,vk::ClearDepthStencilValue(0.f,0));
        cmd.beginRendering(vk::RenderingInfo({},{{0,0},size},1,0,1,&paint,&z));
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics,*pipeline);
        const vk::DeviceSize offset=0;
        cmd.bindVertexBuffers(0,*vertices.handle,offset);
        cmd.bindIndexBuffer(*indices.handle,0,vk::IndexType::eUint32);
        cmd.drawIndexed(count,1,0,0,0);
        if (instances.cards || instances.wood || instances.sprigs)
        {
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics,*grove);
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics,*layout,0,maskSet,nullptr);
            cmd.pushConstants(*layout,vk::ShaderStageFlagBits::eVertex|vk::ShaderStageFlagBits::eFragment,
                              0,sizeof(Params),&frame.params);
            cmd.bindVertexBuffers(0,*quads.handle,offset);
            if (instances.cards) cmd.draw(4,instances.cards,0,0);
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics,*tree);
            if (instances.wood) cmd.draw(26,instances.wood,0,instances.cards);
            if (instances.sprigs) cmd.draw(96,instances.sprigs,0,instances.cards+instances.wood);
        }
        cmd.endRendering();
        if (local)
        {
            auto light=target(shadow,paint.imageLayout,vk::ClearColorValue(std::array{-100.f,0.f,0.f,0.f}));
            cmd.beginRendering(vk::RenderingInfo({},{{0,0},shadowExtent},1,0,1,&light));
            if (!frame.crowns.empty())
            {
                cmd.bindPipeline(vk::PipelineBindPoint::eGraphics,*crown);
                cmd.bindVertexBuffers(0,*spheres.handle,offset);
                cmd.draw(4,uint32_t(frame.crowns.size()),0,0);
            }
            cmd.endRendering();
            auto fine=target(nearShadow,paint.imageLayout,vk::ClearColorValue(std::array{-100.f,0.f,0.f,0.f}));
            cmd.beginRendering(vk::RenderingInfo({},{{0,0},nearExtent},1,0,1,&fine));
            if (!frame.casters.empty())
            {
                cmd.bindPipeline(vk::PipelineBindPoint::eGraphics,*canopy);
                cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics,*layout,0,maskSet,nullptr);
                cmd.bindVertexBuffers(0,*casters.handle,offset);
                cmd.draw(4,uint32_t(frame.casters.size()),0,0);
            }
            cmd.endRendering();
        }
        auto params=frame.params;
        if (!local) params.screen.w=-1;
        Resolve(params,local);
        auto copy=[&](Target& t,Layout layout,vk::DeviceSize start) {
            vk::ImageMemoryBarrier barrier(Access::eMemoryWrite,Access::eTransferRead,layout,
                Layout::eTransferSrcOptimal,VK_QUEUE_FAMILY_IGNORED,VK_QUEUE_FAMILY_IGNORED,*t.image,t.range);
            cmd.pipelineBarrier(Stage::eAllGraphics|Stage::eComputeShader,Stage::eTransfer,{},nullptr,nullptr,barrier);
            vk::BufferImageCopy region(start,0,0,{t.range.aspectMask,0,0,1},{},{size.width,size.height,1});
            cmd.copyImageToBuffer(*t.image,Layout::eTransferSrcOptimal,*output.handle,region);
        };
        copy(colour,paint.imageLayout,0);
        copy(depth,Layout::eShaderReadOnlyOptimal,Pixels()*16);
        cmd.pipelineBarrier(Stage::eTransfer|Stage::eComputeShader,Stage::eHost,{},vk::MemoryBarrier(Access::eTransferWrite|Access::eShaderWrite,Access::eHostRead),nullptr,nullptr);
        cmd.end();
        device->resetFences(*fence);
        vk::SubmitInfo submit;
        submit.setCommandBuffers(cmd);
        queue.submit(submit,*fence);
        if (device->waitForFences(*fence,true,UINT64_MAX)!=vk::Result::eSuccess)
            throw std::runtime_error("Flight raster fence failed");
    }
};

TerrainRaster::TerrainRaster(int width,const std::filesystem::path& shaders)
    : impl(std::make_unique<Impl>(width,shaders)) {}
TerrainRaster::~TerrainRaster()=default;

void TerrainRaster::Draw(std::span<float> depth,std::span<glm::vec3> colour,
                         std::span<float> water)
{
    auto& gpu=*impl;
    const int samples=columns;
    if (samples<=0 || vertices.size()%size_t(samples) || vertices.size()<size_t(samples)*2 ||
        depth.size()!=gpu.Pixels() || colour.size()!=gpu.Pixels() || (!water.empty() && water.size()!=gpu.Pixels()))
        throw std::invalid_argument("Invalid terrain grid or readback dimensions");
    gpu.Run(gpu.Mesh(vertices,samples,closed),*this,!water.empty());
    const auto* src=static_cast<const float*>(gpu.device->mapMemory(*gpu.output.memory,0,gpu.output.capacity));
    PreviewFor(int(gpu.size.height),[&](int y){
        for (size_t i=size_t(y)*gpu.size.width;i<size_t(y+1)*gpu.size.width;++i)
        {
            depth[i]=src[4*gpu.Pixels()+i]*1e5f;
            colour[i]={src[4*i],src[4*i+1],src[4*i+2]};
            if (!water.empty()) water[i]=src[4*i+3];
        }
    });
    gpu.device->unmapMemory(*gpu.output.memory);
}
} // namespace bhr::preview
