#pragma once

// PostProcessGpu/HeadlessGpuPost.h - the GPU post chain without a window: its own Vulkan
// 1.3 device (compute queue, synchronization2), one input image, one GpuPostChain. Grades
// a host Half4 image and reads the result back. Used by PostProcessor --gpu and the
// GpuPost drift tests.

#include "PostProcessCore/PostProcessCore.h"
#include "Renderer/DisplayParams.h"

#include <memory>
#include <string>
#include <vector>

namespace bhr {

class HeadlessGpuPost
{
public:
    HeadlessGpuPost();
    ~HeadlessGpuPost();
    HeadlessGpuPost(const HeadlessGpuPost&) = delete;
    HeadlessGpuPost& operator=(const HeadlessGpuPost&) = delete;

    // Picks the first Vulkan 1.3 device, discrete first (BHR_TEST_GPU=<substring> or
    // BHR_GPU=<substring> picks one by name). shaderDir holds Post/*.spv. False (and
    // `why`) when there is no usable device.
    bool Init(const std::string& shaderDir, std::string* why = nullptr);
    [[nodiscard]] bool Ok() const;
    [[nodiscard]] const std::string& DeviceName() const;

    // Grade `in` (w x h, linear HDR). gpuMs: GPU time of the chain (timestamps);
    // approx: GpuPostChain::LastApproximations of this frame.
    std::vector<geo::Half4> Run(const post::PostProcessSettings& s, int w, int h,
                                const std::vector<geo::Half4>& in,
                                double* gpuMs = nullptr, uint32_t* approx = nullptr);

    // The display pass (Renderer/DisplayPass, Composite/PreviewDisplay.hlsl) on `in`: the
    // transform and the output dither of `p` over the top-left activeW x activeH (0 = all).
    // Pixels outside that rectangle come back zero (not copied).
    std::vector<geo::Half4> RunPreviewDisplay(const DisplayParams& p, int w, int h, const std::vector<geo::Half4>& in,
                                              int activeW = 0, int activeH = 0);

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace bhr
