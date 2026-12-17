#ifndef COMMON_BLACKBODY_HLSLI
#define COMMON_BLACKBODY_HLSLI

// Tanner Helland hue fit for positive temperatures in kelvin. The disk and
// photospheres each apply their own radiance scale to this colour.
float3 BlackbodyRGB(float kelvin)
{
    float t = kelvin / 100.0;
    float r, g, b;
    if (t <= 66.0) { r = 1.0; g = (99.4708025861 * log(t) - 161.1195681661) / 255.0; }
    else { r = 329.698727446 * pow(t - 60.0, -0.1332047592) / 255.0;
           g = 288.1221695283 * pow(t - 60.0, -0.0755148492) / 255.0; }
    if (t >= 66.0) b = 1.0;
    else if (t <= 19.0) b = 0.0;
    else b = (138.5177312231 * log(t - 10.0) - 305.0447927307) / 255.0;
    return saturate(float3(r, g, b));
}

#endif // COMMON_BLACKBODY_HLSLI
