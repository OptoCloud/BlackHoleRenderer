// Post/PostCompat.hlsli - the common subset of C++ and HLSL that PostShared.hlsli is
// written in. Included by DXC (the GPU post chain) and by C++ (PostSettings.h and
// PostKernels.h, inside namespace bhr::post, after <glm>, <cmath>, Utils/Half.h).
//
// Rules for code written against this layer:
//   - vector types float2/float3/float4, uint; build vectors with F2/F3/F4 (HLSL has no
//     float3(x) splat), truncate a float4 with XYZ(v);
//   - math only through the p-prefixed forwards below. In C++ every forward calls exactly
//     the function the original PostProcessCore code called (std::fmax and glm::max stay
//     distinct, plerp is glm::mix), so the CPU reference stays bit-identical;
//   - casts as float(x), int(x), uint(x); no references, no pointers, no lambdas;
//   - PP_CONST for constants, PP_INIT(...) for struct member defaults, PP_IN(T) for a
//     read-only struct parameter, PP_INOUT(T) for a written one;
//   - images are PostImg (read with ImgLoad), arrays PP_BUF(T) (read) or PP_RWBUF(T) (read and
//     write: the VHS work planes); never null, so gate on flags;
//   - bools in structs that are uploaded to the GPU are uint (HLSL bool is 4 bytes).
// Pure ASCII.

#ifndef POST_COMPAT_HLSLI
#define POST_COMPAT_HLSLI

#if defined(__cplusplus)

#define PP_CONST     inline constexpr
#define PP_INIT(...) = __VA_ARGS__
#define PP_IN(T)     const T&
#define PP_INOUT(T)  T&
#define PP_BUF(T)    const T*
#define PP_RWBUF(T)  T*
#define PP_FN        inline

using float2 = glm::vec2;
using float3 = glm::vec3;
using float4 = glm::vec4;
using uint   = std::uint32_t;

using PostImg = const geo::Half4*;

inline float2 F2(float v) { return float2(v); }
inline float3 F3(float v) { return float3(v); }
inline float4 F4(float v) { return float4(v); }
inline float3 XYZ(const float4& v) { return float3(v); }

inline float4 ImgLoad(PostImg img, int x, int y, int w)
{
    const geo::Half4& h = img[static_cast<size_t>(y) * w + x];
    return float4(geo::HalfBitsToFloat(h.x), geo::HalfBitsToFloat(h.y),
                  geo::HalfBitsToFloat(h.z), geo::HalfBitsToFloat(h.w));
}

// std:: scalar forwards (the original code's std::floor, std::exp, ...).
inline float pfloor(float x) { return std::floor(x); }
inline float pexp(float x)   { return std::exp(x); }
inline float pexp2(float x)  { return std::exp2(x); }
inline float plog(float x)   { return std::log(x); }
inline float plog2(float x)  { return std::log2(x); }
inline float psqrt(float x)  { return std::sqrt(x); }
inline float ppow(float x, float y) { return std::pow(x, y); }
inline float pfabs(float x)  { return std::fabs(x); }
inline float pcos(float x)   { return std::cos(x); }
inline float psin(float x)   { return std::sin(x); }
inline float ptan(float x)   { return std::tan(x); }
inline float patan2(float y, float x) { return std::atan2(y, x); }
inline float pfmin(float a, float b) { return std::fmin(a, b); }
inline float pfmax(float a, float b) { return std::fmax(a, b); }
inline bool  pisfinite(float x) { return std::isfinite(x); }
// std::min / std::max / std::clamp (ints, and floats where the original used them).
inline int   pmin(int a, int b) { return std::min(a, b); }
inline int   pmax(int a, int b) { return std::max(a, b); }
inline int   pclamp(int v, int lo, int hi) { return std::clamp(v, lo, hi); }
inline float pminf(float a, float b) { return std::min(a, b); }
inline float pmaxf(float a, float b) { return std::max(a, b); }
// glm:: forwards (float and vector).
inline float  pclamp(float v, float lo, float hi) { return glm::clamp(v, lo, hi); }
inline float2 pclamp(const float2& v, float lo, float hi) { return glm::clamp(v, lo, hi); }
inline float3 pclamp(const float3& v, float lo, float hi) { return glm::clamp(v, lo, hi); }
inline float3 pclamp(const float3& v, const float3& lo, const float3& hi) { return glm::clamp(v, lo, hi); }
inline float3 pmax(const float3& a, const float3& b) { return glm::max(a, b); }
inline float3 pmin(const float3& a, const float3& b) { return glm::min(a, b); }
inline float  plerp(float a, float b, float t) { return glm::mix(a, b, t); }
inline float3 plerp(const float3& a, const float3& b, float t) { return glm::mix(a, b, t); }
inline float  pdot(const float2& a, const float2& b) { return glm::dot(a, b); }
inline float  pdot(const float3& a, const float3& b) { return glm::dot(a, b); }
inline float  plength(const float2& v) { return glm::length(v); }
inline float3 ppow(const float3& x, const float3& y) { return glm::pow(x, y); }
inline float  pradians(float d) { return glm::radians(d); }
inline float3 plog2v(const float3& v) { return float3(std::log2(v.x), std::log2(v.y), std::log2(v.z)); }

#else // HLSL

#define PP_CONST     static const
#define PP_INIT(...)
#define PP_IN(T)     T
#define PP_INOUT(T)  inout T
#define PP_BUF(T)    StructuredBuffer<T>
#define PP_RWBUF(T)  RWStructuredBuffer<T>
#define PP_FN

typedef uint uint32_t;
#define PostImg RWTexture2D<float4>

float2 F2(float v) { return float2(v, v); }
float3 F3(float v) { return float3(v, v, v); }
float4 F4(float v) { return float4(v, v, v, v); }
float3 XYZ(float4 v) { return v.xyz; }

float4 ImgLoad(PostImg img, int x, int y, int w) { return img[uint2(x, y)]; }

float pfloor(float x) { return floor(x); }
float pexp(float x)   { return exp(x); }
float pexp2(float x)  { return exp2(x); }
float plog(float x)   { return log(x); }
float plog2(float x)  { return log2(x); }
float psqrt(float x)  { return sqrt(x); }
float ppow(float x, float y) { return pow(x, y); }
float pfabs(float x)  { return abs(x); }
float pcos(float x)   { return cos(x); }
float psin(float x)   { return sin(x); }
float ptan(float x)   { return tan(x); }
float patan2(float y, float x) { return atan2(y, x); }
float pfmin(float a, float b) { return min(a, b); }
float pfmax(float a, float b) { return max(a, b); }
bool  pisfinite(float x) { return !(isnan(x) || isinf(x)); }
int   pmin(int a, int b) { return min(a, b); }
int   pmax(int a, int b) { return max(a, b); }
int   pclamp(int v, int lo, int hi) { return clamp(v, lo, hi); }
float pminf(float a, float b) { return min(a, b); }
float pmaxf(float a, float b) { return max(a, b); }
float  pclamp(float v, float lo, float hi) { return clamp(v, lo, hi); }
float2 pclamp(float2 v, float lo, float hi) { return clamp(v, lo, hi); }
float3 pclamp(float3 v, float lo, float hi) { return clamp(v, lo, hi); }
float3 pclamp(float3 v, float3 lo, float3 hi) { return clamp(v, lo, hi); }
float3 pmax(float3 a, float3 b) { return max(a, b); }
float3 pmin(float3 a, float3 b) { return min(a, b); }
float  plerp(float a, float b, float t) { return lerp(a, b, t); }
float3 plerp(float3 a, float3 b, float t) { return lerp(a, b, t); }
float  pdot(float2 a, float2 b) { return dot(a, b); }
float  pdot(float3 a, float3 b) { return dot(a, b); }
float  plength(float2 v) { return length(v); }
float3 ppow(float3 x, float3 y) { return pow(x, y); }
float  pradians(float d) { return radians(d); }
float3 plog2v(float3 v) { return log2(v); }

#endif

#endif // POST_COMPAT_HLSLI
