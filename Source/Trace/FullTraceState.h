#pragma once

// Trace/FullTraceState.h - the full render's decision about when to composite again
// (TileRenderer), kept free of Vulkan so the tests can check it on the CPU.

#include <cstdint>

namespace bhr {

// What the last composite (bloom + tonemap) was made from. The output is identified by the
// generation of its binding, not by its handle: a recreated image of the same size may get the
// old handle back, and its contents are undefined until the composite runs again.
struct CompositeKey
{
    uint32_t outputGeneration = 0;
    uint32_t w = 0, h = 0, debugView = 0, maxSteps = 0, ssaa = 0;
    float    exposureEV = 0.f, bloom = 0.f, influence = 0.f, headroom = 1.f;
    bool     skipNormal = false;
    bool operator==(const CompositeKey&) const = default;
};

// Once the trace is complete the composite only runs again when its key changes; re-running it
// every frame cost six barriers, the bloom pyramid and a full-resolution tonemap for an
// identical image. A partial trace composites every frame.
class CompositeCache
{
public:
    // True when the composite must be recorded this frame (and remembers `key`).
    [[nodiscard]] bool Needed(const CompositeKey& key, bool traceComplete)
    {
        if (traceComplete && m_valid && key == m_key)
            return false;
        m_key   = key;
        m_valid = traceComplete;
        return true;
    }
    void Invalidate() { m_valid = false; }

private:
    CompositeKey m_key{};
    bool         m_valid = false;
};

} // namespace bhr
