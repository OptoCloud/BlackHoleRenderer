# VR: SteamVR (OpenVR) head-mounted display support, plus a simulated headset
# for testing the stereo path on a machine with no HMD attached.
#
# The vcpkg `openvr` port ships prebuilt binaries and NO CMake targets, so the
# header and import library are located by hand. When they are missing the module
# still builds: only the simulated headset is available (BHR_HAVE_OPENVR unset).
add_library(VR STATIC
    VRSystem.cpp
    VRSystemInput.cpp
    VRSystemOverlay.cpp
    VRSystemPointer.cpp
    PanelPointer.cpp
)
target_include_directories(VR PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(VR PUBLIC
    Vulkan::Headers
    Utils
)

find_path(OPENVR_INCLUDE_DIR openvr.h)
find_library(OPENVR_LIBRARY openvr_api)
if(OPENVR_INCLUDE_DIR AND OPENVR_LIBRARY)
    message(STATUS "OpenVR found: ${OPENVR_LIBRARY}")
    target_include_directories(VR PRIVATE ${OPENVR_INCLUDE_DIR})
    target_link_libraries(VR PRIVATE ${OPENVR_LIBRARY})
    target_compile_definitions(VR PRIVATE BHR_HAVE_OPENVR=1)
else()
    message(WARNING "OpenVR (openvr_api) not found: SteamVR support disabled, only the simulated headset (--vr-sim) is built.")
endif()
