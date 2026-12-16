// Composite/OutputEncode10.hlsl - Composite/OutputEncode.hlsl writing a 10-bit
// A2B10G10R10 image (rgb10a2) instead of rgba16f: the 10-bit SDR and HDR10 swapchains.

#define OUTPUT_RGB10A2 1
#include "OutputEncode.hlsl"
