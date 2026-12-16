#include "PostProcessCore/PostFramePlan.h"

#include <algorithm>
#include <cmath>

namespace bhr::post {

FramePlan PlanFrame(const PostProcessSettings& s, int w, int h, const PostCaps& caps, const PlanModels& models)
{
    FramePlan p;
    p.w = w;
    p.h = h;
    p.mipW = static_cast<int>(BloomMipDim(static_cast<uint32_t>(w), 0));
    p.mipH = static_cast<int>(BloomMipDim(static_cast<uint32_t>(h), 0));
    p.params = MakePostParams(s);
    const auto run = [&p](PostStage st, bool on) {
        if (on) p.runs |= 1u << static_cast<uint32_t>(st);
    };

    // Camera style: the failing optics and the sensor's blooming spill, before everything.
    p.camera = CameraStressActive(s);
    if (p.camera)
    {
        p.optics = BuildCamOptics(s, w, h);
        p.cracked = models.crack != nullptr && models.crack->Active();
        if (p.cracked && caps.crackScatter)
            p.crackScatter = true;
        else if (p.cracked && std::ranges::any_of(models.crack->binTotal, [](float t) { return t > 0.0f; }))
            p.approx |= kPostApproxCrackScatter;
        run(PostStage::Optics, p.optics.active != 0u || p.cracked);

        p.cam = BuildCamFrame(s, w, h);
        const bool smear = p.cam.sat < 1e3f && p.cam.reset == 0u;
        p.cam.hasSmear = smear ? 1u : 0u;
        if (smear)
        {
            p.smearA = std::exp(-1.0f / std::max(p.cam.bloomLen, 0.5f));
            p.smearK = 0.5f * (1.0f - p.smearA) / p.smearA;
        }
        run(PostStage::Smear, smear);
    }
    else
        p.upset = SensorUpsetAt(s);

    // Radiation hits feed the bloom, so they need it.
    run(PostStage::Hits, s.stressRadiation > 0.0f && s.bloomEnable);

    if (s.bloomEnable)
    {
        run(PostStage::Bloom, true);
        if (s.bloomMode == PostProcessSettings::BloomMode::Lens)
        {
            const LensBloomGrid grid = LensBloomGridSize(s, p.mipW, p.mipH);
            if (caps.maxFftN != 0 && (grid.nx > caps.maxFftN || grid.ny > caps.maxFftN))
            {
                p.approx |= kPostApproxLensGridLimit;
                p.params.bloomMode = kBloomPyramid;
            }
            else
            {
                p.lensBloom = true;
                p.lensGrid  = grid;
            }
        }
    }

    if (s.flareEnable)
    {
        run(PostStage::Flare, true);
        p.autoSources = s.autoSourcesEnable && caps.autoSources;
        if (s.autoSourcesEnable && !caps.autoSources)
            p.approx |= kPostApproxAutoSources;
        if (s.ghostsEnable && s.ghostSource == PostProcessSettings::GhostSource::Image)
        {
            p.imageGhosts = caps.imageGhosts;
            if (!caps.imageGhosts)
            {
                p.approx |= kPostApproxImageGhosts;
                p.params.ghostSource = kGhostPoints;   // the point ghosts of the explicit lights
            }
        }
    }

    // The display image, then what acts on it.
    run(PostStage::Composite, true);
    p.grain = s.grainEnable;
    if (s.glitchStyle == PostProcessSettings::GlitchStyle::Classic)
        p.classicFailure = s.stressThermal > 0.0f;
    else
        p.link = BuildLinkFrame(s, w, h);
    run(PostStage::Grain, p.grain && !caps.fuseComposite);
    run(PostStage::ClassicFailure, p.classicFailure && !caps.fuseComposite);
    run(PostStage::Link, p.link.active != 0u);

    if (s.vhsEnable && s.vhsWear > 0.0f && w > 0 && h > 0)
    {
        p.vhs = BuildVhsFrame(s, w, h);
        run(PostStage::Vhs, true);
    }
    // PostStage::Dither never runs in the chain: the 8-bit sinks dither (PostPhase::Output).
    return p;
}

} // namespace bhr::post
