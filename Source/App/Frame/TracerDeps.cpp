// Init info of the black-hole tracers (App/Frame/TracerDeps.h).

#include "App/Frame/TracerDeps.h"
#include "BlackHole/BlackHoleRenderer.h"
#include "FlatSpace/SkyRenderer.h"
#include "Renderer/Renderer.h"

namespace bhr {

SparseRenderer::InitInfo MakeSparseInfo(const TracerDeps& d, VkExtent2D extent, VkImage out, VkImageView outView,
                                        bool singlePrecision)
{
    SparseRenderer::InitInfo info{};
    info.gpu                  = d.renderer.Gpu();
    info.extent               = extent;
    info.outputImage          = out;
    info.outputImageView      = outView;
    info.blackHoleRenderer    = &d.blackHole;
    info.skyRenderer          = &d.sky;
    info.singlePrecision      = singlePrecision;
    return info;
}

TileRenderer::InitInfo MakeTileInfo(const TracerDeps& d, VkExtent2D extent, const BlackHoleParams& body)
{
    TileRenderer::InitInfo info{};
    info.gpu                  = d.renderer.Gpu();
    info.extent               = extent;
    info.outputImage          = d.renderer.GetStorageImage();
    info.outputImageView      = d.renderer.GetStorageImageView();
    info.blackHoleRenderer    = &d.blackHole;
    info.params               = &body;
    info.skyRenderer          = &d.sky;
    return info;
}

} // namespace bhr
