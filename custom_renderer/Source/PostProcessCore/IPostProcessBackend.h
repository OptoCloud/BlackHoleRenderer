#pragma once

// PostProcessCore/IPostProcessBackend.h — the backend-neutral interface the
// post-process layer dispatches through (originally mirroring the since-removed
// IGeodesicBackend). One implementation runs the PostProcessCore math (a CUDA
// backend existed and was removed):
//
//   post::CpuPostProcessBackend: PostProcessCore on a CPU thread pool.
//
// This interface is Vulkan-free: post-process operates on
// plain Half4 (RGBA16F) buffers the backend owns. The caller writes linear HDR
// into InputBuffer(), drives the stages, and reads the graded result from
// OutputBuffer(). The renderer fills InputBuffer() from its converged hdrColor
// (readback / interop) and uploads OutputBuffer() to the display image; the
// PostProcessor CLI fills it from an EXR and reads it back to an EXR layer. Same
// code, no Vulkan dependency in the backend.
//
// The stages are split (not one Apply call) to drive the viewport refinement
// pipeline preview -> raw -> postprocessed: the app presents after each stage so
// the grade resolves visibly (bloom pyramid -> composite+tonemap -> grain).

#include "PostProcessCore/PostProcessCore.h"

#include <cstdint>

namespace bhr::post {

class IPostProcessBackend
{
public:
    virtual ~IPostProcessBackend() = default;

    // Allocates the input/output/bloom buffers for a w x h frame. Returns false
    // on failure (the CPU backend always succeeds).
    virtual bool Init(uint32_t frameWidth, uint32_t frameHeight) = 0;
    virtual void Shutdown() = 0;
    virtual void Resize(uint32_t frameWidth, uint32_t frameHeight) = 0;

    // Host-accessible frame buffers (w*h Half4). Caller writes linear HDR into
    // InputBuffer() before StageComposite; reads the grade from OutputBuffer()
    // after the stages it ran.
    virtual Half4*   InputBuffer()  = 0;
    virtual Half4*   OutputBuffer() = 0;
    virtual uint32_t Width()  const = 0;
    virtual uint32_t Height() const = 0;

    // Refinement stages — present the viewport after each:
    //   StageBloom     — build the internal bright pyramid from InputBuffer().
    //                    No-op when neither bloom nor flare is enabled.
    //   StageFlare     — physically-based lens flare into the internal flare
    //                    buffer from InputBuffer() (diffraction PSF + ghosts,
    //                    over the explicit point emitters, plus opt-in unresolved
    //                    auto sources). No-op when flare is off.
    //   StageComposite — InputBuffer() (+ bloom/flare) + exposure + tone map
    //                    -> OutputBuffer() (display-referred RGBA16F).
    //   StageGrain     — film grain in place on OutputBuffer(). No-op when off.
    virtual void StageBloom(const PostProcessSettings& settings)     = 0;
    virtual void StageFlare(const PostProcessSettings& settings)     = 0;
    virtual void StageComposite(const PostProcessSettings& settings) = 0;
    virtual void StageGrain(const PostProcessSettings& settings)     = 0;

    // Camera stress & failure (POST-PROCESSING ONLY, PostProcessor CLI; see the
    // "Camera stress" block in PostProcessCore.h). Neither touches InputBuffer().
    //   StageSensorHits    - radiation hits into a PRIVATE copy of the input that
    //                        feeds the bloom pyramid (so hits bloom). Run before
    //                        StageBloom. No-op when stressRadiation <= 0 or bloom
    //                        is off. (The composite adds the hits themselves.)
    //   StageSensorFailure - readout failures in place on OutputBuffer(), after
    //                        grain: the Classic glitch look, or (Physical) the
    //                        link and codec failures. No-op when their strength
    //                        is 0. (Physical sensor heat and noise act in the
    //                        composite, on the HDR signal.)
    //   StageOptics        - Camera style only: the failing optics (defocus, astigmatism,
    //                        cracks, rolling shutter) into a PRIVATE copy of the input
    //                        that the hits, bloom and composite then read, plus the
    //                        sensor's blooming spill. Run first. No-op otherwise.
    virtual void StageOptics(const PostProcessSettings& settings)        = 0;
    virtual void StageSensorHits(const PostProcessSettings& settings)    = 0;
    virtual void StageSensorFailure(const PostProcessSettings& settings) = 0;

    // The recording medium, last: the graded display image recorded to and played back
    // from VHS tape (plan P6, PostVhs.hlsli), in place on OutputBuffer(). No-op unless
    // vhsEnable is set and vhsWear > 0.
    virtual void StageVhs(const PostProcessSettings& settings) = 0;

    // Convenience: the whole chain in one call (renderer / non-progressive
    // paths). Deliberately WITHOUT the camera-stress stages: the renderer never
    // runs them (stress strengths stay 0 there).
    void Apply(const PostProcessSettings& settings)
    {
        StageBloom(settings);
        StageFlare(settings);
        StageComposite(settings);
        StageGrain(settings);
    }

    // The full offline chain with camera stress (PostProcessor CLI only).
    // With all stress strengths 0 it is bit-identical to Apply().
    void ApplyWithCameraStress(const PostProcessSettings& settings)
    {
        StageOptics(settings);
        StageSensorHits(settings);
        StageBloom(settings);
        StageFlare(settings);
        StageComposite(settings);
        StageGrain(settings);
        StageSensorFailure(settings);
        StageVhs(settings);
    }

    virtual bool        IsAvailable() const = 0;
    virtual const char* Name()        const = 0;
};

} // namespace bhr::post
