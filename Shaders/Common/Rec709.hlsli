#ifndef COMMON_REC709_HLSLI
#define COMMON_REC709_HLSLI

// Linear sRGB / Rec. 709 luminance. Keep HDR values above one.
// Included inside namespace bhr by Utils/Color.h on the CPU.
#ifdef __cplusplus
inline float Rec709Luminance(const glm::vec3& rgb)
{
    using float3 = glm::vec3;
    using glm::dot;
#else
float Rec709Luminance(float3 rgb)
{
#endif
    return dot(rgb, float3(0.2126f, 0.7152f, 0.0722f));
}

#endif // COMMON_REC709_HLSLI
