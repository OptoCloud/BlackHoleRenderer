#pragma once

#include "Utils/Math.h"
#include "VR/PanelPointer.h"

#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace bhr {

// --------------------------------------------------------------------------
// VRSystem - head-mounted display access.
//
// Two backends behind one interface:
//   OpenVR    - SteamVR. Poses, per-eye frusta and frame submission go through
//               the OpenVR compositor (Vulkan texture submission).
//   Simulated - no runtime, no headset: a fixed stereo rig with a slow synthetic
//               head sway. Exists so the stereo render path and the frame-rate
//               controller can be run and measured on any machine.
//
// No OpenVR type leaks out of this header. Conventions handed to the caller are
// OpenVR's, which are also the renderer's view-space conventions: right-handed,
// +X right, +Y up, -Z forward, distances in metres.
// --------------------------------------------------------------------------
// The part of a submitted image the compositor uses, in texture coordinates of the
// whole image (u right, v down from the top-left texel corner). The default is all of it.
// At namespace scope: a nested struct with default member initialisers is incomplete
// for those initialisers until its class ends, so GCC rejects it as a `= {}` default
// argument of a member function of that class.
struct VRTextureBounds
{
    float uMin = 0.0f, vMin = 0.0f;
    float uMax = 1.0f, vMax = 1.0f;
};

// Where a controller's tip is relative to its device (render-model component "tip"), found
// once the model is loaded. Plain data so the header carries no OpenVR type.
struct VRTipLookup
{
    uint32_t device = 0xFFFFFFFFu;
    bool     known = false;
    DMat4    tipFromDevice{1.0};
    uint32_t cooldown = 0;     // frames until the next attempt
};

class VRSystem
{
public:
    enum class Backend { None, OpenVR, Simulated };

    struct VulkanHandles
    {
        VkInstance       instance       = VK_NULL_HANDLE;
        VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
        VkDevice         device         = VK_NULL_HANDLE;
        VkQueue          queue          = VK_NULL_HANDLE;
        uint32_t         queueFamily    = 0;
    };

    VRSystem() = default;
    ~VRSystem();

    VRSystem(const VRSystem&) = delete;
    VRSystem& operator=(const VRSystem&) = delete;

    // Must run BEFORE the Vulkan instance is created: the compositor dictates
    // instance and device extensions. Returns false (and stays inactive) when no
    // runtime / headset is available; the caller then runs as a desktop app.
    bool Init(bool simulate);
    void Shutdown();

    [[nodiscard]] bool    IsActive() const   { return m_backend != Backend::None; }
    [[nodiscard]] Backend GetBackend() const { return m_backend; }
    [[nodiscard]] const std::string& GetHmdName() const { return m_hmdName; }
    [[nodiscard]] float   GetDisplayHz() const { return m_displayHz; }

    // Vulkan extensions the compositor needs. Empty for the simulated headset.
    [[nodiscard]] std::vector<std::string> GetInstanceExtensions() const;
    [[nodiscard]] std::vector<std::string> GetDeviceExtensions(VkPhysicalDevice physicalDevice) const;

    // Per-eye render target size the runtime recommends (includes the user's
    // SteamVR supersampling setting).
    [[nodiscard]] VkExtent2D GetEyeExtent() const { return m_eyeExtent; }

    // Per-eye optics. eye: 0 = left, 1 = right.
    //   GetEyeToHead: eye pose in head space (carries the IPD offset).
    //   GetEyeTangents: frustum half-angle tangents, GL sense (bottom < top, +Y up).
    [[nodiscard]] DMat4 GetEyeToHead(int eye) const;
    void GetEyeTangents(int eye, double& left, double& right, double& bottom, double& top) const;

    // The eye's hidden-area mesh (pixels the lenses never show): a triangle list in texture
    // coordinates, u right, v down, [0, 1] (VR/HiddenAreaMask.h). Empty when the headset has
    // none. The simulated headset has none unless BHR_VR_SIM_HIDDEN=1, which gives it a
    // stand-in (an ellipse and a nose cut-out) to exercise the path.
    [[nodiscard]] std::vector<Vec2> GetHiddenAreaMesh(int eye) const;

    // Pump runtime events. Sets QuitRequested() when SteamVR asks the app to exit.
    void PollEvents();
    [[nodiscard]] bool QuitRequested() const { return m_quit; }

    // Blocks until the compositor wants the next frame, then latches the head
    // pose that frame must be rendered with.
    void WaitGetPoses();
    [[nodiscard]] bool HasHeadPose() const { return m_headValid; }
    // Head pose in tracking space (tracking-from-head), metres.
    [[nodiscard]] const DMat4& GetHeadPose() const { return m_head; }

    // ---- Hand controllers (SteamVR legacy input; none on the simulated headset) ----
    struct Controller
    {
        bool  connected = false;
        bool  poseValid = false;
        DMat4 pose{1.0};          // tracking-from-controller, metres. -Z points forward.
        Vec2  stick{0.0f};        // thumbstick; a touched trackpad when there is no stick
        float trigger = 0.0f;     // 0..1
        float grip = 0.0f;        // 0..1 where the controller reports it
        bool  triggerClick = false;
        bool  gripClick = false;
        bool  stickClick = false;
        bool  menu = false;       // application-menu / B button
        bool  a = false;          // A / X button
        bool  thumbTouch = false; // a thumb resting on the stick or the pad
        bool  aimValid = false;
        DMat4 aim{1.0};           // tracking-from-tip: the pointing pose, -Z is the ray (the grip pose when the model has no tip)
    };
    // hand: 0 = left, 1 = right. Latched by WaitGetPoses.
    [[nodiscard]] const Controller& GetController(int hand) const { return m_controllers[hand & 1]; }

    // The pointer's view of a hand: aim ray, trigger, stick, thumb. hand: 0 = left, 1 = right.
    [[nodiscard]] vrpanel::HandInput GetHand(int hand) const;
    // A short buzz on a hand's controller (hover and press ticks). No-op without a controller.
    void Haptic(int hand, float seconds, float amplitude);

    // The pointer drawn in the headset: a short beam from the controller tip and a dot on the
    // panel, each its own overlay. Tracking-space inputs; hide with the visible flags false.
    struct PointerVisual
    {
        bool  beamVisible = false;
        DVec3 beamOrigin{0.0};
        DVec3 beamDir{0.0, 0.0, -1.0};
        bool  dotVisible = false;
        DMat4 dotPose{1.0};       // tracking-from-dot; the dot's +Z faces the viewer
        bool  pressed = false;
    };
    // False until the overlay interface exists (never on the simulated headset).
    [[nodiscard]] bool PointerVisualsAvailable() const;
    void SetPointerVisual(int hand, const PointerVisual& v);
    static constexpr double kBeamLengthM = 0.25;

    // ---- In-headset panel (SteamVR overlay). Not available on the simulated headset. ----
    // Creates the overlay on first use. False when there is no overlay interface.
    bool EnsureOverlay();
    [[nodiscard]] bool HasOverlay() const { return m_overlay != 0; }
    void SetOverlayVisible(bool visible);
    // Fixed to the head (HUD): pose of the panel centre in head space.
    void SetOverlayHeadLocked(const DMat4& headFromOverlay, float widthMeters);
    // Bends the panel into a cylinder: curvature = width / (2 pi r) for a viewer at the axis (a
    // head-locked HUD wraps the field of view); near 0 is flat. (0..1].
    void SetOverlayCurvature(float curvature);
    // Fixed in the room (menu): pose of the panel centre in tracking space.
    void SetOverlayInTracking(const DMat4& trackingFromOverlay, float widthMeters);
    // Hand the panel image over. Same rules as Submit: TRANSFER_SRC_OPTIMAL layout,
    // commands already submitted to `vk.queue`.
    void SubmitOverlay(const VulkanHandles& vk, VkImage image, uint32_t width, uint32_t height, VkFormat format);

    using TextureBounds = VRTextureBounds;

    // Hand one eye's finished image to the compositor. The image must be in
    // VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL and the commands that fill it must
    // already be submitted to `vk.queue`. `bounds`: the rectangle holding the eye's
    // view (the compositor resamples only that, once, for its lens distortion).
    // No-op for the simulated headset.
    void Submit(int eye, const VulkanHandles& vk, VkImage image,
                uint32_t width, uint32_t height, VkFormat format,
                const TextureBounds& bounds = {});

private:
    Backend     m_backend   = Backend::None;
    std::string m_hmdName;
    float       m_displayHz = 90.0f;
    VkExtent2D  m_eyeExtent{};
    DMat4       m_head{1.0};
    bool        m_headValid = false;
    bool        m_quit      = false;
    bool        m_submitErrorLogged = false;
    Controller  m_controllers[2];
    uint64_t    m_overlay = 0;      // vr::VROverlayHandle_t, 0 = none
    std::array<VRTipLookup, 2> m_tip;
    std::array<uint32_t, 2>    m_handDevice{0xFFFFFFFFu, 0xFFFFFFFFu};   // OpenVR device index of each hand
    std::array<uint64_t, 2>    m_dotOverlay{};
    std::array<uint64_t, 2>    m_beamOverlay{};
    std::array<bool, 2>        m_dotPressed{};
    bool        m_pointerErrorLogged = false;
    bool        m_overlayErrorLogged = false;

    // Simulated headset clock.
    double      m_simStart   = 0.0;
    double      m_simNextVsync = 0.0;
};

} // namespace bhr
