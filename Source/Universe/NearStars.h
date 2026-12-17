#pragma once

// Universe/NearStars.h - the generated stars around the camera, packed for the GPU.
//
// The generator (Generator.h) makes every star near the camera as a real object with a
// position, luminosity and temperature. The shaders draw those inside a radius (the
// starfield's own hashed stars take over beyond it), so they have to find, per ray, the few
// stars near its direction. The stars are binned by direction from the camera on a cube map
// (N x N per face), and the GPU reads the bins and the stars straight from a buffer by
// device address: a ray looks up its bin (and the neighbours within its pixel footprint) and
// walks that bin's stars.
//
// Pure CPU: the layout is unit-tested, and Shaders/FlatSpace/Starfield.hlsli reads it.
//
// Buffer layout (bytes):
//   uint   binStart[6*N*N + 2]  index of each bin's first star; the last is the star count.
//                               Bin 6*N*N is the "close" list: stars whose disc looks bigger than
//                               kNearStarCloseRad (so it can reach past its own direction bin).
//                               Every ray walks it.
//   (padded to a multiple of 16 bytes)
//   Star   stars[count]         32 bytes each, grouped by bin:
//                                 float4 posL  = (x, y, z) pc from the camera, luminosity (Lsun)
//                                 float4 temp  = (temperature K, 0, 0, 0)
// Positions are in the tier frame (the world's axes), the frame rays are in.

#include <array>
#include <cstdint>
#include <string>
#include <span>
#include <vector>

#include "Universe/Generator.h"
#include "Universe/PlanetSystem.h"
#include "Utils/Math.h"

namespace bhr::universe {

// The renderer, navigation list and gravity model resolve the same system.
inline constexpr double kSystemRangePc = 0.01;
constexpr int kNearStarBins = 16;     // per face side
constexpr double kNearStarCloseRad = 0.002;  // rad: a star looking bigger than this goes in the close list (the shader reads the 3 x 3 bins within 5 sigma + 0.001, about 0.0035 at 1080p and under 0.002 at 4K: a disc past that would be cut at its bin edge; stars this big are only giants seen from within a few 1e-4 pc, so the list stays short)

// Radius in parsecs of a star of luminosity L (Lsun) and temperature T (K); the shader's SfRadiusPc.
double NearStarRadiusPc(double lumSolar, double tempK);

// The bin of a direction: face (0..5 = +x -x +y -y +z -z) * N*N + row * N + column.
// The same function is in Starfield.hlsli (NearStarBin).
int NearStarBin(const DVec3& dir, int bins);

// CPU-only identities for resolving the two largest apparent bodies.
struct OrbitalBody
{
    ObjectId id{};
    uint32_t record = 0;
    double apparent = 0;
};

struct NearStarBuffer
{
    std::array<OrbitalBody,2> bodies{};
    int                   bins = kNearStarBins;
    std::vector<uint32_t> binStart;     // 6*N*N + 1
    std::vector<float>    stars;        // 8 floats per star, grouped by bin
    uint32_t              count = 0;

    // The bytes in the layout above.
    size_t   ByteSize() const;
    void     Write(void* dst) const;
    // The byte offset of the first star (after the padded bin table).
    size_t   StarOffset() const;
};

// One star, for lists and for picking: where it is from the camera (tier frame, pc) and what it is.
struct NearStarInfo
{
    uint64_t    id = 0;
    DVec3       rel{0.0};       // pc from the camera, tier frame
    double      distPc = 0.0;
    float       lum = 1.0f;     // Lsun
    float       temp = 5772.0f; // K
    double      radiusPc = 0.0;
    char        cls = 'G';      // O B A F G K M
};

// Spectral class letter from the surface temperature.
char SpectralClass(double tempK);
// A short stable designation from the star's id, for example "SP-3F9A0C21".
std::string StarDesignation(uint64_t id);

// The stars of a galaxy within a radius of a point. Caches the stars it generated (a larger
// ball than asked for), so a camera that moves a little rebuilds only the binning.
class NearStarField
{
public:
    // `cameraModelPc`: the camera in the galaxy's model frame (pc from its centre).
    // `modelToTier`: GalaxyToTier(g). Stars come out in the tier frame, relative to the camera.
    void Build(const Galaxy& g, const DVec3& cameraModelPc, const glm::dmat3& modelToTier,
               double radiusPc, int bins, NearStarBuffer& out);

    // The `n` stars nearest `cam` (model frame) in the cache, nearest first, with positions
    // rotated into the tier frame. Only stars the last Build covered are certain to be found.
    size_t NearestInto(const DVec3& cam, const glm::dmat3& modelToTier, std::span<NearStarInfo> out) const;
    std::vector<NearStarInfo> Nearest(const DVec3& cam, const glm::dmat3& modelToTier, size_t n) const;

    DVec3 HostPositionPc() const { return m_hostPosition; }
    const Star& Host() const { return m_star; }
    // Local system at the common orbital epoch. Offsets are in tier axes.
    std::span<const Planet> Planets(uint64_t id) const
    {
        return id == m_star.id ? std::span<const Planet>(m_planets) : std::span<const Planet>{};
    }

    // Stars generated into the cache so far (for tests).
    size_t CachedCount() const { return m_cache.size(); }
    uint32_t CacheRebuilds() const { return m_rebuilds; }

private:
    DVec3 m_hostPosition{0};
    Star m_star{};
    std::vector<Planet> m_planets;
    struct Cached { DVec3 pos; float lum; float temp; uint64_t id; float mass, radius; };
    std::vector<Cached> m_cache;
    DVec3    m_cacheCentre{0.0};
    double   m_cacheRadius = -1.0;
    uint64_t m_cacheSeed = 0;
    uint32_t m_rebuilds = 0;
    bool     m_valid = false;
};

} // namespace bhr::universe
