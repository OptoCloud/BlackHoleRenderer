// VRSystemPointer.cpp - the hand pointer's runtime side: the aim ray handed to the pointer,
// haptic ticks, and the beam and dot overlays that show where it points.

#include "VRSystemInternal.h"

#include "Utils/Log.h"

#if BHR_HAVE_OPENVR
#include <openvr.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace bhr {

namespace {

#if BHR_HAVE_OPENVR

constexpr uint32_t kDotPixels = 48;
constexpr double   kDotWidthM = 0.012;
constexpr uint32_t kBeamTexW = 8, kBeamTexH = 250;                         // 250 rows of 1 mm
constexpr double   kBeamWidthM = 0.001 * kBeamTexW;                        // so the strip is kBeamLengthM long
constexpr uint32_t kBeamSortOrder = 200, kDotSortOrder = 300;              // above the panel (0)

// A round pointer dot: a dark ring for contrast on any panel, a bright (or accent while pressed) fill.
std::vector<uint8_t> DotPixels(bool pressed)
{
    std::vector<uint8_t> px(static_cast<size_t>(kDotPixels) * kDotPixels * 4, 0);
    const double c = 0.5 * (kDotPixels - 1);
    for (uint32_t y = 0; y < kDotPixels; ++y)
        for (uint32_t x = 0; x < kDotPixels; ++x)
        {
            const double r = std::hypot(x - c, y - c) / (0.5 * kDotPixels);       // 0 centre, 1 texture edge
            const double edge = std::clamp((0.95 - r) / 0.06, 0.0, 1.0);          // soft outer edge
            const double fill = std::clamp((0.62 - r) / 0.06, 0.0, 1.0);          // inside the ring
            const double a = edge;
            uint8_t* p = &px[(static_cast<size_t>(y) * kDotPixels + x) * 4];
            const double dark = 20.0, light = 255.0;
            const double g = pressed ? 150.0 : 255.0, b = pressed ? 40.0 : 255.0;
            p[0] = static_cast<uint8_t>(dark + (light - dark) * fill);
            p[1] = static_cast<uint8_t>(dark + (g - dark) * fill);
            p[2] = static_cast<uint8_t>(dark + (b - dark) * fill);
            p[3] = static_cast<uint8_t>(255.0 * a * 0.92);
        }
    return px;
}

// The beam: a thin soft line, strongest at the tip (the last row) and fading to nothing at the far end.
std::vector<uint8_t> BeamPixels()
{
    std::vector<uint8_t> px(static_cast<size_t>(kBeamTexW) * kBeamTexH * 4, 0);
    const double c = 0.5 * (kBeamTexW - 1);
    for (uint32_t y = 0; y < kBeamTexH; ++y)
    {
        const double along = static_cast<double>(y) / (kBeamTexH - 1);             // 0 far end, 1 at the tip
        const double fade = along * along;
        for (uint32_t x = 0; x < kBeamTexW; ++x)
        {
            const double d = (x - c) / 1.3;
            const double a = std::exp(-0.5 * d * d) * fade * 0.75;
            uint8_t* p = &px[(static_cast<size_t>(y) * kBeamTexW + x) * 4];
            p[0] = 140; p[1] = 205; p[2] = 255;
            p[3] = static_cast<uint8_t>(255.0 * a);
        }
    }
    return px;
}

uint64_t CreateSmallOverlay(vr::IVROverlay* ov, const std::string& key, const char* name, double widthM, uint32_t sort)
{
    vr::VROverlayHandle_t h = vr::k_ulOverlayHandleInvalid;
    if (ov->CreateOverlay(key.c_str(), name, &h) != vr::VROverlayError_None)
        return 0;
    ov->SetOverlayInputMethod(h, vr::VROverlayInputMethod_None);
    ov->SetOverlayWidthInMeters(h, static_cast<float>(widthM));
    ov->SetOverlaySortOrder(h, sort);
    return h;
}

#endif

} // namespace

vrpanel::HandInput VRSystem::GetHand(int hand) const
{
    const Controller& c = m_controllers[hand & 1];
    vrpanel::HandInput in;
    in.trigger = c.trigger;
    in.triggerClick = c.triggerClick;
    in.stick = c.stick;
    in.thumbTouch = c.thumbTouch;
    if (c.connected && c.aimValid)
    {
        const DVec3 o = DVec3(c.aim[3]);
        const DVec3 d = DVec3(c.aim * DVec4(0.0, 0.0, -1.0, 0.0));
        const double len = glm::length(d);
        // A tracking glitch can hand over a NaN or a degenerate matrix: no aim then.
        if (std::isfinite(len) && len > 1e-6 && std::isfinite(o.x + o.y + o.z))
        {
            in.aimValid = true;
            in.aim.origin = o;
            in.aim.dir = d / len;
        }
    }
    return in;
}

void VRSystem::Haptic(int hand, float seconds, float amplitude)
{
#if BHR_HAVE_OPENVR
    if (m_backend == Backend::OpenVR && m_controllers[hand & 1].connected)
        vrdetail::Pulse(vr::VRSystem(), m_handDevice[hand & 1], seconds, amplitude);
#else
    (void) hand; (void) seconds; (void) amplitude;
#endif
}

bool VRSystem::PointerVisualsAvailable() const
{
#if BHR_HAVE_OPENVR
    return m_backend == Backend::OpenVR && vr::VROverlay() != nullptr && !m_pointerErrorLogged;
#else
    return false;
#endif
}

void VRSystem::SetPointerVisual(int hand, const PointerVisual& v)
{
#if BHR_HAVE_OPENVR
    if (m_backend != Backend::OpenVR)
        return;
    vr::IVROverlay* ov = vr::VROverlay();
    if (!ov)
        return;
    const int h = hand & 1;
    const char* side = h == 0 ? "left" : "right";

    // The beam: a strip along the ray from the tip, its face turned to the head.
    if (v.beamVisible && m_beamOverlay[h] == 0)
    {
        m_beamOverlay[h] = CreateSmallOverlay(ov, std::string("blackhole.renderer.beam.") + side, "Pointer beam", kBeamWidthM, kBeamSortOrder);
        if (m_beamOverlay[h] == 0)
        {
            if (!m_pointerErrorLogged)
                LOG_WARN("VR: could not create the pointer beam overlay");
            m_pointerErrorLogged = true;
        }
        else
        {
            const std::vector<uint8_t> px = BeamPixels();
            ov->SetOverlayRaw(m_beamOverlay[h], const_cast<uint8_t*>(px.data()), kBeamTexW, kBeamTexH, 4);
        }
    }
    if (m_beamOverlay[h] != 0)
    {
        if (v.beamVisible)
        {
            const DVec3 y = glm::normalize(v.beamDir);
            const DVec3 mid = v.beamOrigin + y * (0.5 * kBeamLengthM);
            DVec3 z = m_headValid ? DVec3(m_head[3]) - mid : DVec3(0.0, 0.0, 1.0);
            z -= y * glm::dot(z, y);
            if (glm::length(z) < 1e-6)
                z = std::abs(y.y) < 0.9 ? glm::cross(y, DVec3(0, 1, 0)) : glm::cross(y, DVec3(1, 0, 0));
            z = glm::normalize(z);
            const DVec3 x = glm::cross(y, z);
            DMat4 m(1.0);
            m[0] = DVec4(x, 0.0); m[1] = DVec4(y, 0.0); m[2] = DVec4(z, 0.0); m[3] = DVec4(mid, 1.0);
            const vr::HmdMatrix34_t t = vrdetail::ToHmd34(m);
            ov->SetOverlayTransformAbsolute(m_beamOverlay[h], vr::TrackingUniverseStanding, &t);
            ov->ShowOverlay(m_beamOverlay[h]);
        }
        else
            ov->HideOverlay(m_beamOverlay[h]);
    }

    // The dot: on the panel at the hit, the same orientation, a few millimetres towards the viewer.
    if (v.dotVisible && (m_dotOverlay[h] == 0))
    {
        m_dotOverlay[h] = CreateSmallOverlay(ov, std::string("blackhole.renderer.cursor.") + side, "Pointer dot", kDotWidthM, kDotSortOrder);
        if (m_dotOverlay[h] == 0)
        {
            if (!m_pointerErrorLogged)
                LOG_WARN("VR: could not create the pointer dot overlay");
            m_pointerErrorLogged = true;
        }
        else
        {
            m_dotPressed[h] = v.pressed;
            const std::vector<uint8_t> px = DotPixels(v.pressed);
            ov->SetOverlayRaw(m_dotOverlay[h], const_cast<uint8_t*>(px.data()), kDotPixels, kDotPixels, 4);
        }
    }
    if (m_dotOverlay[h] != 0)
    {
        if (v.dotVisible)
        {
            if (v.pressed != m_dotPressed[h])
            {
                m_dotPressed[h] = v.pressed;
                const std::vector<uint8_t> px = DotPixels(v.pressed);
                ov->SetOverlayRaw(m_dotOverlay[h], const_cast<uint8_t*>(px.data()), kDotPixels, kDotPixels, 4);
            }
            const vr::HmdMatrix34_t t = vrdetail::ToHmd34(v.dotPose);
            ov->SetOverlayTransformAbsolute(m_dotOverlay[h], vr::TrackingUniverseStanding, &t);
            ov->ShowOverlay(m_dotOverlay[h]);
        }
        else
            ov->HideOverlay(m_dotOverlay[h]);
    }
#else
    (void) hand; (void) v;
#endif
}

} // namespace bhr
