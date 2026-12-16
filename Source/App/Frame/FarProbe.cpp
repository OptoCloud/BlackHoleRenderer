// The sky-only tier's point of light and the unloaded tier (App/Frame/FarProbe.h).

#include "App/Frame/FarProbe.h"
#include "App/Frame/TracerDeps.h"
#include "App/FarTier.h"
#include "App/State/LiveView.h"
#include "BlackHole/BlackHoleRenderer.h"
#include "Renderer/Renderer.h"
#include "Scene/Camera.h"
#include "Utils/Env.h"
#include "Utils/Log.h"

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace bhr {

void ReleaseFarProbe(FarProbe& probe, Renderer& renderer)
{
    if (!probe.ready)
        return;
    probe.tracer.Shutdown(renderer.GetDevice(), renderer.GetAllocator());
    probe.hdr.Destroy(renderer.GetAllocator(), renderer.GetDevice());
    probe.ready = false;
}

void SetTracerUnloaded(const TracerDeps& deps, LiveView& live, FarProbe& probe, bool unloaded)
{
    if (unloaded == live.tracerUnloaded)
        return;
    Renderer& renderer = deps.renderer;
    vkDeviceWaitIdle(renderer.GetDevice());
    const VkExtent2D ext = unloaded ? VkExtent2D{1u, 1u} : renderer.GetRenderExtent();
    live.sparse.Resize(MakeSparseInfo(deps, ext, renderer.GetStorageImage(), renderer.GetStorageImageView(),
                                      live.previewSinglePrecision));
    ReleaseFarProbe(probe, renderer);   // the probe goes too; it is rebuilt on the next probe
    live.tracerUnloaded = unloaded;
    LOG_INFO("Far tier: preview tracer {}", unloaded ? "unloaded (targets freed)" : "reloaded");
}

namespace {

void UpdateFarPoint(const SkyLensCtx& c, const BlackHoleParams& bp, const Camera& camera, double fovY, uint32_t heightPx,
                    double now)
{
    Renderer& renderer = c.deps.renderer;
    FarProbe& p = c.probe;
    const DVec3  rel    = camera.GetWorldPosition() - bp.center;      // hole -> camera
    const double d      = glm::length(rel);
    const double reach  = FarFeatureRadius(bp) + 4.0 * bp.mass;
    const double sigma  = 0.5 * fovY / std::max(heightPx, 1u);         // half a pixel
    if (reach <= 4.0 * bp.mass || d <= 2.0 * reach)
    {
        renderer.SetSkyPoint(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    // Re-measure when the parameters or the viewing angle changed (at most 4 times a
    // second); in between only the distance changes, and the flux of an unresolved
    // source simply falls as 1/d^2.
    GpuBlackHole bh = ToGpu(bp);
    bh.camVel = Vec4(0.0f);
    const DVec3 dir     = rel / d;
    const bool  changed = p.fluxDist <= 0.0 || std::memcmp(&bh, &p.fluxBh, sizeof(bh)) != 0 ||
                          glm::dot(dir, p.fluxDir) < std::cos(glm::radians(1.0));
    if (changed && now - p.fluxTime >= 0.25)
    {
        constexpr uint32_t kProbe = 32;
        VkDevice     device    = renderer.GetDevice();
        VmaAllocator allocator = renderer.GetAllocator();
        if (!p.ready)
        {
            p.hdr.Create(allocator, device, kProbe, kProbe, VK_FORMAT_R16G16B16A16_SFLOAT,
                                 VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
            p.tracer.Init(MakeSparseInfo(c.deps, {kProbe, kProbe}, p.hdr.GetImage(), p.hdr.GetView(),
                                         c.live.previewSinglePrecision));
            p.tracer.SetFixedDensity(1.0f);
            p.ready = true;
        }
        p.tracer.SetWeakFieldImpact(-1.0f);
        p.tracer.SetPreviewSteps(static_cast<uint32_t>(std::clamp(c.live.set.previewSteps, 16, 4096)));

        // Frame the hole region with a margin; the border pixels are sky. The probe
        // looks from at most 10^4 M along the same line of sight: an unresolved source
        // dims exactly as 1/d^2 beyond that, and the single-precision tracer cannot
        // start a ray 10^7 M out (positions there resolve to a few M).
        const double     dProbe = std::min(d, 1.0e4 * bp.mass);
        const DVec3      eye    = bp.center + dir * dProbe;
        const double     fov    = 2.0 * std::atan(1.4 * reach / dProbe);
        const CameraData cam    = LookAtCameraData(eye, bp.center, fov, 1.0,
                                                   camera.GetNearPlane(), std::max(2.0 * dProbe, 1.0),
                                                   Vec2(static_cast<float>(kProbe), static_cast<float>(kProbe)));
        const std::vector<uint16_t> px = renderer.RenderAndReadbackRGBA16F(
            p.hdr.GetImage(), kProbe, kProbe, [&](VkCommandBuffer cmd) {
                // The probe sits 10^4 M out: the ship's 4-velocity (aberration, Doppler) belongs
                // to the ship, not to this camera, and is cleared like in the change test above.
                BlackHoleParams probeBp = bp;
                probeBp.cameraVel = DVec4(0.0);
                c.deps.blackHole.Record(cmd, probeBp);
                p.tracer.Render(cmd, cam, /*cameraMoved=*/true);
            });
        if (px.size() == static_cast<size_t>(kProbe) * kProbe * 4)
        {
            auto at = [&](uint32_t x, uint32_t y, int c) {
                return static_cast<double>(glm::unpackHalf1x16(px[(y * kProbe + x) * 4 + c]));
            };
            // Sky level: the median of the border ring, per channel.
            DVec3 sky(0.0);
            for (int c = 0; c < 3; ++c)
            {
                std::vector<double> ring;
                for (uint32_t i = 0; i < kProbe; ++i)
                {
                    ring.push_back(at(i, 0, c));          ring.push_back(at(i, kProbe - 1, c));
                    ring.push_back(at(0, i, c));          ring.push_back(at(kProbe - 1, i, c));
                }
                std::nth_element(ring.begin(), ring.begin() + ring.size() / 2, ring.end());
                sky[c] = ring[ring.size() / 2];
            }
            // Flux = sum of the excess radiance times each pixel's solid angle.
            const double pixAngle = 2.0 * std::tan(0.5 * fov) / kProbe;
            DVec3 flux(0.0);
            for (uint32_t y = 0; y < kProbe; ++y)
                for (uint32_t x = 0; x < kProbe; ++x)
                {
                    // Off-axis pixels of a flat image plane subtend less: cos^3.
                    const double tx = ((x + 0.5) / kProbe * 2.0 - 1.0) * std::tan(0.5 * fov);
                    const double ty = ((y + 0.5) / kProbe * 2.0 - 1.0) * std::tan(0.5 * fov);
                    const double c3 = std::pow(1.0 + tx * tx + ty * ty, -1.5);
                    for (int c = 0; c < 3; ++c)
                    {
                        const double v = at(x, y, c);
                        if (std::isfinite(v))
                            flux[c] += std::max(v - sky[c], 0.0) * pixAngle * pixAngle * c3;
                    }
                }
            static const bool farLog = EnvFlag("BHR_FAR_LOG");
            if (farLog)
                LOG_INFO("Far point: probe at {:.4g} M, flux ({:.4g}, {:.4g}, {:.4g}) rad*sr, sky ({:.3g}, {:.3g}, {:.3g})",
                         dProbe / bp.mass, flux.x, flux.y, flux.z, sky.x, sky.y, sky.z);
            p.flux     = flux;
            p.fluxDist = dProbe;
            p.fluxDir  = dir;
            p.fluxBh   = bh;
        }
        p.fluxTime = now;
    }

    if (p.fluxDist <= 0.0)
    {
        renderer.SetSkyPoint(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    const double  k = (p.fluxDist / d) * (p.fluxDist / d);
    renderer.SetSkyPoint(static_cast<float>(p.flux.x * k), static_cast<float>(p.flux.y * k),
                           static_cast<float>(p.flux.z * k), static_cast<float>(sigma));
}

} // namespace

void UpdateSkyLens(const SkyLensCtx& c, const BlackHoleParams& body, const Camera& camera, RenderMode requested,
                   uint32_t heightPx, double now)
{
    Renderer& renderer = c.deps.renderer;
    const DVec3 rel = body.center - camera.GetWorldPosition();
    const bool  lens = requested == RenderMode::Progressive;
    renderer.SetSkyLens(static_cast<float>(rel.x), static_cast<float>(rel.y), static_cast<float>(rel.z),
                        lens ? static_cast<float>(body.mass) : 0.0f);
    if (lens)
        UpdateFarPoint(c, body, camera, camera.GetFovY(), heightPx, now);
    else
        renderer.SetSkyPoint(0.0f, 0.0f, 0.0f, 0.0f);
}

} // namespace bhr
