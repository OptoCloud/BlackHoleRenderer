#pragma once

#include "Renderer/Buffer.h"
#include "Renderer/Image.h"
#include "Renderer/VkUnique.h"
#include "UI/CabinPose.h"

namespace bhr {

class Renderer;

class Cabin
{
public:
    ~Cabin();
    void Draw(Renderer& renderer, const CabinPose& pose);

private:
    void Init(Renderer& renderer);
    UniquePipelineLayout m_layout;
    UniquePipeline m_pipeline;
    Buffer m_vertices;
    Image m_depth;
    uint32_t m_count = 0;
};

} // namespace bhr
