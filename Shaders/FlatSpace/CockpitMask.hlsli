// Inside the opaque dashboard in App/Ui/Cockpit.cpp, with a guard band
// for reconstruction. Only the desktop live view enables this test.
bool BehindConsole(uint2 pixel, uint width, uint height)
{
    float2 uv = (float2(pixel) + 0.5) / float2(width, height);
    // Continuous lower tub covers this band at every allowed lean.
    return uv.y > 0.90;
}
