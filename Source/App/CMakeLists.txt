# The pure-CPU part of the app (no Vulkan / ImGui), shared with the tests: the app state
# structs in State/ and their free functions.
add_library(AppCore STATIC
    Timeline.cpp
    OrbitalMaps.cpp
    FlightModel.cpp
    ExportMetadata.cpp   # observer, ship, forces and time blocks of the EXR metadata
    UserSettings.cpp
    ScenarioJson.cpp
    State/UiShell.cpp
    State/CameraMotion.cpp
    State/ModeState.cpp
    State/PostState.cpp
    State/Scene.cpp
    State/TimelinePlayer.cpp
    State/VrGovernor.cpp
    State/VrEye.cpp
    State/DesktopInput.cpp
    State/Ship.cpp
    State/WindowPacing.cpp     # the window's saved start state, frame limit choices
    State/DisplaySettings.cpp
    State/ExportSettings.cpp   # the display picture's export settings
    Frame/FrameView.cpp
    Ui/PlaybackStrip.cpp
    CommandLine.cpp
)
target_include_directories(AppCore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(AppCore PUBLIC Utils Platform View Physics Universe BlackHole PostProcessBackend Assets nlohmann_json::nlohmann_json)
target_link_libraries(AppCore PRIVATE CLI11::CLI11)   # CommandLine.cpp only

add_executable(BlackHoleRenderer
    Main.cpp
    Application.cpp
    KeyBindings.cpp
    ApplicationVR.cpp
    ApplicationUI.cpp
    ApplicationScene.cpp   # mesh import and sky reloads
    ApplicationCapture.cpp # saved EXR of a trace, metadata block
    Ui/Inspector.cpp
    Ui/SkyPanel.cpp
    Ui/VrPanel.cpp
    Ui/VrPointerFeed.cpp
    Ui/BodyPanel.cpp
    Capture.cpp
    Frame.cpp
    Calibration.cpp
    # The frame's steps (free functions over narrow contexts).
    Frame/FarProbe.cpp
    Frame/FramePacing.cpp
    Frame/FramePrepare.cpp
    Frame/FramePresent.cpp
    Frame/DisplayOutput.cpp
    Frame/FrameRecord.cpp
    Frame/TracerDeps.cpp
    VrFrame.cpp
    ScenarioIO.cpp
    SettingsIO.cpp
    UiExec.cpp
    # The GUI: main menu, side panel, pause menu, render mode, HUD, timeline, stats.
    Ui/Cockpit.cpp
    Ui/CornerHud.cpp
    Ui/Hud.cpp
    Ui/JobControls.cpp
    Ui/MainMenu.cpp
    Ui/PauseScreens.cpp
    Ui/PostPanels.cpp
    Ui/RenderStudio.cpp
    Ui/SidePanel.cpp
    Ui/ExportUi.cpp
    Ui/StatsOverlay.cpp
    Ui/TimelineUi.cpp
)
target_include_directories(BlackHoleRenderer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
# --version; Main.cpp only, so a version bump recompiles one file.
set_source_files_properties(Main.cpp PROPERTIES COMPILE_DEFINITIONS "BHR_VERSION=\"${PROJECT_VERSION}\"")
bhr_vulkan_executable(BlackHoleRenderer)

target_link_libraries(BlackHoleRenderer PRIVATE
    AppCore
    Renderer
    Platform
    UI
    View
    Assets
    FlatSpace
    Progressive
    BlackHole
    Trace
    Utils
    VR                 # SteamVR (OpenVR) headset support
    PostProcessBackend # the CPU post-process (export reference)
    PostProcessGpu     # the same grade on the GPU (live preview, VR)
    nfd::nfd            # nativefiledialog-extended - native cross-platform file dialogs
)

bhr_copy_shaders(BlackHoleRenderer)

# Main-menu assets (background still) next to the executable.
add_custom_command(TARGET BlackHoleRenderer POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/Assets/Menu" "$<TARGET_FILE_DIR:BlackHoleRenderer>/Assets/Menu"
    COMMENT "Copying main-menu assets to output directory"
)
