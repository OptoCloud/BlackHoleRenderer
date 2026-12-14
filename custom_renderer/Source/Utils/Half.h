#pragma once

// Utils/Half.h - portable float -> IEEE binary16 packing for host (and CUDA)
// code that fills VK_FORMAT_R16G16B16A16_SFLOAT buffers directly: the
// post-process backends, FlareLab and ParticleLab. Software conversion, so a
// plain host compiler builds it and the CPU and CUDA paths pack bit-identically.

#include "Utils/GpuQualifiers.h"
#include "Utils/Math.h"

#include <cstdint>
#include <cstring>

namespace bhr::geo {

// Packed VK_FORMAT_R16G16B16A16_SFLOAT texel, byte-identical to what a Vulkan
// RWTexture2D<float4> with [[vk::image_format("rgba16f")]] stores.
struct Half4 { uint16_t x, y, z, w; };

// Portable IEEE-754 binary32 -> binary16, round-to-nearest-even, with overflow
// to +/-inf and flush-to-zero on subnormal-half underflow (HDR color does not
// need subnormal halfs). Used on BOTH host and device so CPU and CUDA paths pack
// bit-identically. The alternative, __float2half_rn on device vs a software
// path on host, risks a 1-ulp mismatch between them.
BHR_HD inline uint16_t FloatToHalfBits(float f)
{
    uint32_t bits;
    // Bit-cast without UB on either compiler.
    std::memcpy(&bits, &f, sizeof(bits));

    const uint32_t sign     = (bits >> 16) & 0x8000u;
    const int32_t  exp      = static_cast<int32_t>((bits >> 23) & 0xFFu) - 127 + 15;
    const uint32_t mantissa = bits & 0x7FFFFFu;

    if (((bits >> 23) & 0xFFu) == 0xFFu) // inf / nan
        return static_cast<uint16_t>(sign | 0x7C00u | (mantissa ? 0x200u : 0u));
    if (exp >= 0x1F)                     // overflow -> inf
        return static_cast<uint16_t>(sign | 0x7C00u);
    if (exp <= 0)                        // subnormal-half range -> flush to zero
        return static_cast<uint16_t>(sign);

    // Round mantissa to 10 bits, round-to-nearest-even.
    uint32_t m = mantissa >> 13;
    const uint32_t rem = mantissa & 0x1FFFu;
    if (rem > 0x1000u || (rem == 0x1000u && (m & 1u)))
    {
        ++m;
        if (m == 0x400u) // mantissa overflow carries into exponent
            return static_cast<uint16_t>(sign | (static_cast<uint32_t>(exp + 1) << 10));
    }
    return static_cast<uint16_t>(sign | (static_cast<uint32_t>(exp) << 10) | m);
}

BHR_HD inline Half4 ToHalf4(const Vec3& rgb, float a)
{
    Half4 h;
    h.x = FloatToHalfBits(rgb.x);
    h.y = FloatToHalfBits(rgb.y);
    h.z = FloatToHalfBits(rgb.z);
    h.w = FloatToHalfBits(a);
    return h;
}

// The inverse of FloatToHalfBits, exact (every half is a float).
BHR_HD inline float HalfBitsToFloat(uint16_t h)
{
    const uint32_t sign = static_cast<uint32_t>(h & 0x8000u) << 16;
    uint32_t       exp  = (h >> 10) & 0x1Fu;
    uint32_t       man  = h & 0x3FFu;
    uint32_t       bits;

    if (exp == 0u)
    {
        if (man == 0u)
            bits = sign;                       // +/- zero
        else
        {
            // Subnormal half -> normalized float.
            int e = -1;
            do { man <<= 1; ++e; } while ((man & 0x400u) == 0u);
            man &= 0x3FFu;
            const uint32_t fe = static_cast<uint32_t>(127 - 15 - e);
            bits = sign | (fe << 23) | (man << 13);
        }
    }
    else if (exp == 0x1Fu)
        bits = sign | 0x7F800000u | (man << 13); // inf / nan
    else
    {
        const uint32_t fe = exp - 15u + 127u;
        bits = sign | (fe << 23) | (man << 13);
    }

    float f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
}

// One texel of VK_FORMAT_B10G11R11_UFLOAT_PACK32: R in bits 0-10 and G in bits 11-21 as
// unsigned 11-bit floats (5-bit exponent, 6-bit mantissa), B in bits 22-31 as an unsigned
// 10-bit float (5-bit exponent, 5-bit mantissa). Each is a half float without its sign bit
// and with the low mantissa bits dropped (truncated: at most 1.6 % / 3.1 % low).
// Negative and NaN inputs become 0: the format has no sign, and a NaN texel would poison
// everything that filters it.
BHR_HD inline uint32_t PackB10G11R11(float r, float g, float b)
{
    const uint32_t hr = (r > 0.0f) ? (static_cast<uint32_t>(FloatToHalfBits(r)) & 0x7FFFu) : 0u;
    const uint32_t hg = (g > 0.0f) ? (static_cast<uint32_t>(FloatToHalfBits(g)) & 0x7FFFu) : 0u;
    const uint32_t hb = (b > 0.0f) ? (static_cast<uint32_t>(FloatToHalfBits(b)) & 0x7FFFu) : 0u;
    return (hr >> 4) | ((hg >> 4) << 11) | ((hb >> 5) << 22);
}

} // namespace bhr::geo
