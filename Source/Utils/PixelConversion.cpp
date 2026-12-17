#include "Utils/PixelConversion.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>

#ifdef BHR_SIMD
#include <hwy/foreach_target.h>
#include <hwy/highway.h>

HWY_BEFORE_NAMESPACE();
namespace bhr::geo::HWY_NAMESPACE {
namespace hn = hwy::HWY_NAMESPACE;

// Match FloatToHalfBits even on targets whose native half instructions
// preserve denormals or propagate NaN payloads. Bias by half a discarded
// unit minus one plus the retained low bit for round-to-nearest-even.
template<class D, class V>
auto Narrow(D d, V f)
{
    const auto bits = hn::BitCast(d, f);
    const auto mag = bits & hn::Set(d, 0x7fffffffu);
    const auto sign = hn::ShiftRight<16>(bits) & hn::Set(d, 0x8000u);
    constexpr unsigned discard = 23 - 10;
    constexpr uint32_t rebias = (127 - 15) << 23;
    const auto odd = hn::ShiftRight<discard>(mag) & hn::Set(d, 1u);
    const auto rounded = mag + hn::Set(d, (1u << (discard-1)) - 1) + odd;
    const auto half = hn::ShiftRight<discard>(rounded - hn::Set(d, rebias));
    const auto finite = hn::IfThenElse(mag < hn::Set(d, rebias + (1u << 23)),
                                      hn::Zero(d), hn::Min(half, hn::Set(d, 0x7c00u)));
    return sign | hn::IfThenElse(mag > hn::Set(d, 0x7f800000u), hn::Set(d, 0x7e00u), finite);
}

template<class D, class V>
auto Widen(D d, V bits)
{
    const hn::Rebind<float,D> df;
    const auto sign = hn::ShiftLeft<16>(bits & hn::Set(d, 0x8000u));
    const auto mag = bits & hn::Set(d, 0x7fffu);
    const auto shifted = hn::ShiftLeft<13>(mag);
    const auto normal = shifted + hn::Set(d, (127u - 15u) << 23);
    const auto special = shifted | hn::Set(d, 0x7f800000u);
    // A binary16 subnormal is the integer significand times 2^-24.
    const auto tiny = hn::BitCast(d, hn::ConvertTo(df,mag) * hn::Set(df, 0x1p-24f));
    const auto large = hn::IfThenElse(mag < hn::Set(d, 0x7c00u), normal, special);
    return hn::BitCast(df, sign | hn::IfThenElse(mag < hn::Set(d, 0x400u), tiny, large));
}

// Move packed bytes through a local vector-sized array. This avoids
// indexing across distinct Half4 members as if they were one uint16_t[].
template<bool pack, class Src, class Dst>
void Convert(Src* src, Dst* dst, size_t channels)
{
    constexpr size_t capacity = 16;
    const hn::CappedTag<uint32_t,capacity> d;
    const hn::Rebind<uint16_t,decltype(d)> dh;
    const hn::Rebind<float,decltype(d)> df;
    std::array<uint16_t,capacity> values;
    const size_t lanes = hn::Lanes(d);
    for (size_t i=0; i<channels; i+=lanes)
    {
        const size_t n = std::min(lanes, channels-i);
        if constexpr (pack)
        {
            const auto input = hn::LoadN(df,src+i,n);
            hn::StoreU(hn::TruncateTo(dh,Narrow(d,input)),dh,values.data());
            std::memcpy(dst+i*sizeof(uint16_t),values.data(),n*sizeof(uint16_t));
        }
        else
        {
            std::memcpy(values.data(),src+i*sizeof(uint16_t),n*sizeof(uint16_t));
            const auto input = hn::PromoteTo(d,hn::LoadN(dh,values.data(),n));
            hn::StoreN(Widen(d,input),df,dst+i,n);
        }
    }
}

void Pack(const float* src,std::byte* dst,size_t channels) { Convert<true>(src,dst,channels); }
void Unpack(const std::byte* src,float* dst,size_t channels) { Convert<false>(src,dst,channels); }

void Cube(const float* src,uint32_t* dst,size_t pixels)
{
    const hn::ScalableTag<float> df;
    const hn::Rebind<uint32_t,decltype(df)> d;
    const size_t lanes = hn::Lanes(df);
    size_t i = 0;
    for (; i+lanes<=pixels; i+=lanes)
    {
        auto r=hn::Zero(df), g=r, b=r, a=r;
        hn::LoadInterleaved4(df,src+4*i,r,g,b,a);
        const auto positive = [&](auto v) {
            return Narrow(d,hn::IfThenElseZero(v>hn::Zero(df),v));
        };
        const auto red = hn::ShiftRight<4>(positive(r));
        const auto green = hn::ShiftRight<4>(positive(g));
        const auto blue = hn::ShiftRight<5>(positive(b));
        hn::StoreU(red | hn::ShiftLeft<11>(green) | hn::ShiftLeft<22>(blue),d,dst+i);
    }
    for (; i<pixels; ++i)
        dst[i] = PackB10G11R11(src[4*i],src[4*i+1],src[4*i+2]);
}

} // namespace bhr::geo::HWY_NAMESPACE
HWY_AFTER_NAMESPACE();
#endif

#if !defined(BHR_SIMD) || HWY_ONCE
namespace bhr::geo {
static_assert(sizeof(Half4)==4*sizeof(uint16_t));
#ifdef BHR_SIMD
HWY_EXPORT(Pack);
HWY_EXPORT(Unpack);
HWY_EXPORT(Cube);
#endif

void PackHalfPixels(std::span<const float> rgba, std::span<Half4> dst)
{
    if (rgba.size()/4 < dst.size()) throw std::invalid_argument("Short RGBA source");
#ifdef BHR_SIMD
    HWY_DYNAMIC_DISPATCH(Pack)(rgba.data(),std::as_writable_bytes(dst).data(),4*dst.size());
#else
    for (size_t i=0; i<dst.size(); ++i)
        dst[i] = ToHalf4(Vec3(rgba[4*i],rgba[4*i+1],rgba[4*i+2]),rgba[4*i+3]);
#endif
}

void UnpackHalfPixels(std::span<const Half4> src, std::span<float> rgba)
{
    if (rgba.size()%4 || rgba.size()/4 > src.size()) throw std::invalid_argument("Invalid RGBA destination");
#ifdef BHR_SIMD
    HWY_DYNAMIC_DISPATCH(Unpack)(std::as_bytes(src).data(),rgba.data(),rgba.size());
#else
    for (size_t i=0; i<rgba.size()/4; ++i)
    {
        const auto [r,g,b,a] = src[i];
        rgba[4*i] = HalfBitsToFloat(r);
        rgba[4*i+1] = HalfBitsToFloat(g);
        rgba[4*i+2] = HalfBitsToFloat(b);
        rgba[4*i+3] = HalfBitsToFloat(a);
    }
#endif
}

void PackCubePixels(std::span<const float> rgba, std::span<uint32_t> dst)
{
    if (rgba.size()/4 < dst.size()) throw std::invalid_argument("Short cubemap source");
#ifdef BHR_SIMD
    HWY_DYNAMIC_DISPATCH(Cube)(rgba.data(),dst.data(),dst.size());
#else
    for (size_t i=0; i<dst.size(); ++i)
        dst[i] = PackB10G11R11(rgba[4*i],rgba[4*i+1],rgba[4*i+2]);
#endif
}

} // namespace bhr::geo
#endif
