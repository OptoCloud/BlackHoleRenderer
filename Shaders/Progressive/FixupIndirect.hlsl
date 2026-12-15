// Progressive/FixupIndirect.hlsl - Post-GenerateSamples helper.
//
// Reads the sample count and writes VkDispatchIndirectCommand (groupX, Y, Z)
// into the same buffer at offsets [1..3]. The transport pass is dispatched
// with vkCmdDispatchIndirect using offset=4 bytes into this buffer.

struct Push
{
    uint workgroupSize;   // matches the numthreads.x of SparseTransport
    uint maxSamples;
};

[[vk::push_constant]] Push pc;

[[vk::binding(0, 0)]] RWStructuredBuffer<uint> g_SampleCountBuf;

[numthreads(1, 1, 1)]
void main()
{
    uint count = min(g_SampleCountBuf[0], pc.maxSamples);
    uint groups = (count + pc.workgroupSize - 1u) / pc.workgroupSize;
    g_SampleCountBuf[1] = groups;
    g_SampleCountBuf[2] = 1u;
    g_SampleCountBuf[3] = 1u;
    // Clamp stored count so SparseTransport doesn't read past the cap.
    g_SampleCountBuf[0] = count;
}
