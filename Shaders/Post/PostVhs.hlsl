// Post/PostVhs.hlsl - one stage of the VHS record/playback chain (Post/PostVhs.hlsli), the
// stage and the tape generation in the push constants (n = stage, elemStride = generation,
// lineStride = groups per row of the 2D dispatch). Thread shape per stage: VhsStageThreads.
// The source stage reads g_Src (the graded display image), the display stage writes g_Dst.
#include "Post/PostGpu.hlsli"
#include "Post/PostVhs.hlsli"

[numthreads(64, 1, 1)]
void main(uint3 gid : SV_GroupID, uint3 lid : SV_GroupThreadID)
{
    const uint stage = pc.n, gen = pc.elemStride;
    const uint t = (gid.y * pc.lineStride + gid.x) * 64u + lid.x;
    if (t >= VhsStageThreads(g_Vhs, stage)) return;
    const int N = g_Vhs[0].N;
    if (stage == kVhsStSource)        VhsSourceSample(g_VhsWork, g_Vhs, g_Src, int(t) / N, int(t) % N);
    else if (stage == kVhsStRecord)   VhsRecordLine(g_VhsWork, g_Vhs, int(t), gen);
    else if (stage == kVhsStRecLoops) VhsRecLoops(g_VhsWork, g_Vhs, int(t), gen);
    else if (stage == kVhsStSynth)    VhsSynthLine(g_VhsWork, g_Vhs, int(t), gen);
    else if (stage == kVhsStHead)     VhsHeadSample(g_VhsWork, g_Vhs, int(t) / N, int(t) % N, gen);
    else if (stage == kVhsStRead)     VhsReadSample(g_VhsWork, g_Vhs, int(t) / N, int(t) % N, gen);
    else if (stage == kVhsStRfFilter) VhsRfFilterLine(g_VhsWork, g_Vhs, int(t));
    else if (stage == kVhsStDemod)    VhsDemodSample(g_VhsWork, g_Vhs, int(t) / N, int(t) % N);
    else if (stage == kVhsStLuma)     VhsLumaLine(g_VhsWork, g_Vhs, int(t));
    else if (stage == kVhsStLoops)    VhsLoops(g_VhsWork, g_Vhs, int(t), gen);
    else if (stage == kVhsStChroma)   VhsChromaLine(g_VhsWork, g_Vhs, int(t));
    else if (stage == kVhsStLoops2)   VhsLoops2(g_VhsWork, g_Vhs, int(t));
    else if (stage == kVhsStDoc)      VhsDocColumn(g_VhsWork, g_Vhs, int(t) / N, int(t) % N);
    else if (stage == kVhsStOut)      VhsOutSample(g_VhsWork, g_Vhs, int(t) / N, int(t) % N, gen);
    else if (stage == kVhsStDisplay)
    {
        const int w = g_Vhs[0].w;
        const int x = int(t) % w, y = int(t) / w;
        g_Dst[uint2(x, y)] = Half4Texel(VhsDisplayPixel(g_VhsWork, g_Vhs, x, y), 1.0f);
    }
}
