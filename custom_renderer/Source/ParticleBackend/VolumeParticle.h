#pragma once

namespace bhr::particle {

// Unpacked render input. Never reconstruct thermal data from display-point tags.
// Positions are BH-local KS coordinates; the preview transport uses flat rays.
struct VolumeParticle
{
    float x, y, z, mass;
    float internalEnergy, smoothingLength, pad0, pad1;
};
static_assert(sizeof(VolumeParticle) == 32);

} // namespace bhr::particle
