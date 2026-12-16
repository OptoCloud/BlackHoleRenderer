// Post/PostFrameTypes.hlsli - the per-frame blocks the host builds once per frame and the
// GPU receives in PostFrameGpu (PostGpu.hlsli): the physical style's sensor registers
// (SensorUpset) and link (LinkFrame), the camera style's optics (CamOptics) and frame
// (CamFrame); and the crack field sample (CamCrackSample) the host's LensCrack builds too.
// The effects that read them are PostStress.hlsli and PostCamera.hlsli.
// Part of the shared post-process source (PostShared.hlsli includes every part), compiled
// by C++ and DXC; rules in PostCompat.hlsli. Pure ASCII.

#ifndef POST_FRAME_TYPES_HLSLI
#define POST_FRAME_TYPES_HLSLI

#include "Post/PostCommon.hlsli"

PP_CONST int kLinkMaxDrops  = 6;
PP_CONST int kLinkMaxSlices = 8;
PP_CONST int   kCamMaxFrags    = 16;
PP_CONST int   kCamMaxBlocks   = 12;

// The register state of the camera this frame (one per frame, built on the host).
struct SensorUpset
{
    float gain     PP_INIT(1.0f);   // gain register step
    float offset   PP_INIT(0.0f);   // black-level register step (exposed units)
    uint  adcClear PP_INIT(0u);     // ADC bits stuck low
    uint  adcSet   PP_INIT(0u);     // ADC bits stuck high
    uint  reset    PP_INIT(0u);     // the camera resets this frame: black
};

struct LinkSlice
{
    int  m0   PP_INIT(0);
    int  n    PP_INIT(0);
    int  mode PP_INIT(0);
    int  age  PP_INIT(0);
    int  mvx  PP_INIT(0);
    int  mvy  PP_INIT(0);
    uint seed PP_INIT(0u);
};

struct LinkFrame
{
    uint      active PP_INIT(0u);
    int       nDrops PP_INIT(0);
    int       dropY[kLinkMaxDrops] PP_INIT({});
    int       dropN[kLinkMaxDrops] PP_INIT({});
    int       dropMode[kLinkMaxDrops] PP_INIT({});
    int       rollV PP_INIT(0);
    int       rollBar PP_INIT(0);
    int       shearY PP_INIT(-1);
    int       shearX PP_INIT(0);
    int       shearK PP_INIT(0);
    int       slipY PP_INIT(-1);
    int       slipX PP_INIT(0);
    int       slipRows PP_INIT(0);
    float     flipRate PP_INIT(0.0f);
    uint      flipSeed PP_INIT(0u);
    int       gmx PP_INIT(0);
    int       gmy PP_INIT(0);
    int       nSlices PP_INIT(0);
    LinkSlice slice[kLinkMaxSlices];
    int       jpegRow PP_INIT(-1);
    int       jpegBx0 PP_INIT(0);
    int       jpegShift PP_INIT(0);
    float     jdY PP_INIT(0.0f);
    float     jdCb PP_INIT(0.0f);
    float     jdCr PP_INIT(0.0f);
    uint      jpegSeed PP_INIT(0u);
};

struct CamOptics
{
    uint   active PP_INIT(0u);
    float  ra PP_INIT(0.0f);       // blur ellipse semi-axes, px: along / across the axis
    float  rb PP_INIT(0.0f);
    uint   axial PP_INIT(0u);      // along tidalAxis, else radial about the centre
    float2 axis PP_INIT(float2(1.0f, 0.0f));
    int    taps PP_INIT(0);
    uint   rs PP_INIT(0u);         // rolling shutter
    float  rot[9] PP_INIT({1, 0, 0, 0, 1, 0, 0, 0, 1});
    float  focal PP_INIT(1.0f);    // px
    float  readout PP_INIT(0.0f);  // readout time, frames
    float  expo PP_INIT(1.0f);
};

struct CamBlock
{
    int   x0 PP_INIT(0);
    int   y0 PP_INIT(0);
    int   x1 PP_INIT(0);
    int   y1 PP_INIT(0);
    int   kind PP_INIT(0);        // 0 black, 1 stuck code, 2 garbage words, 3 displaced read, 4 gain step
    int   dx PP_INIT(0);          // displaced read offset
    int   dy PP_INIT(0);
    float level PP_INIT(0.0f);    // stuck code (display) or gain
    uint  seed PP_INIT(0u);
    uint  latched PP_INIT(0u);    // a register upset held until the watchdog reset
};

struct CamFrame
{
    uint     active PP_INIT(0u);
    uint     reset  PP_INIT(0u);  // watchdog reset: this frame is a dark frame
    float    t PP_INIT(0.0f);
    float    q PP_INIT(0.0f);
    float    dmg PP_INIT(0.0f);
    float    expo PP_INIT(1.0f);
    float    sat PP_INIT(1e30f);  // full well, exposed units
    float    dark PP_INIT(0.0f);  // median dark level, exposed units
    float    ne PP_INIT(20000.0f); // electrons per exposed unit
    float    flick PP_INIT(1.0f); // frame gain (supply sag)
    float    bandPhase PP_INIT(0.0f);
    float    bandPer PP_INIT(14.0f);
    float    barY PP_INIT(0.0f);
    float    barW PP_INIT(1.0f);
    float    barS PP_INIT(0.0f);
    float    hotFrac PP_INIT(0.0f);
    float    deadFrac PP_INIT(0.0f);
    float    stuckFrac PP_INIT(0.0f);
    float    colFrac PP_INIT(0.0f);
    float    rowRate PP_INIT(0.0f);
    float    partRate PP_INIT(0.0f);
    int      bank PP_INIT(32);    // columns per ADC bank
    uint     fs PP_INIT(0u);
    int      nBlocks PP_INIT(0);
    CamBlock blk[kCamMaxBlocks];
    float    bloomLen PP_INIT(0.0f); // blooming spill length, px
    uint     hasSmear PP_INIT(0u);   // the blooming spill image is valid
};

// A pixel's view through the cracked element: the fragments in its footprint, each with
// its own image shift and area share, and the share of the light reaching the sensor.
struct CamCrackSample
{
    int    n PP_INIT(0);
    float2 shift[kCamMaxFrags] PP_INIT({});
    float  w[kCamMaxFrags] PP_INIT({});
    float  direct PP_INIT(1.0f);
};

#endif // POST_FRAME_TYPES_HLSLI
