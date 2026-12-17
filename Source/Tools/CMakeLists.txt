# SkyPreview: CPU look-dev renders of the procedural sky (the shared SkyModel.hlsli,
# hashed star field included) to PNG, without booting the app and its GPU sky cubemap.
add_executable(SkyPreview SkyPreview.cpp)
target_link_libraries(SkyPreview PRIVATE Sky Utils Assets BlackHole CLI11::CLI11)   # Assets: the PNG writer; BlackHole: BlackHoleParams.h

# The standalone CPU LensFlare/FilmGrain tools were retired:
# their effects now live once in the shared PostProcessCore, run on CUDA/CPU, and
# are exposed by the standalone PostProcessor CLI (Source/PostProcessor).


add_executable(PlanetPreview PlanetPreview.cpp TerrainRaster.cpp)
target_link_libraries(PlanetPreview PRIVATE Universe Atmosphere Assets CLI11::CLI11 fmt::fmt Vulkan::Headers ${BHR_VULKAN_LIB})
if(TARGET ShadersCopy)
    add_dependencies(PlanetPreview ShadersCopy)
endif()

# GoldenTool: golden-image regression on EXR channels (derive tolerances from N renders, compare).
add_executable(GoldenTool GoldenTool.cpp)
target_link_libraries(GoldenTool PRIVATE Assets Utils CLI11::CLI11 fmt::fmt nlohmann_json::nlohmann_json)
