add_library(Assets STATIC
    ImageLoader.cpp
    ExrWriter.cpp
    ExrReader.cpp     # every EXR channel as floats (golden-image compare)
    GoldenCompare.cpp # statistical per-channel image compare, derived tolerances
    GoldenJson.cpp    # tolerance files
    ImageWriter.cpp   # the one stb_image_write implementation (PNG output for the tools)
    MeshBvh.cpp
)
target_include_directories(Assets PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
# PostProcessCore/OutputDither.h (header only) includes Post/PostDither.hlsli from Shaders/.
target_include_directories(Assets PRIVATE ${PROJECT_SOURCE_DIR}/Shaders)

target_include_directories(Assets PRIVATE ${Stb_INCLUDE_DIR})
target_link_libraries(Assets PUBLIC Utils OpenEXR::OpenEXR)

# Mesh import (MeshBvh.cpp): tinygltf is header-only in vcpkg and parses with nlohmann-json.
find_path(TINYGLTF_INCLUDE_DIRS "tiny_gltf.h")
target_include_directories(Assets PRIVATE ${TINYGLTF_INCLUDE_DIRS})
target_link_libraries(Assets PRIVATE nlohmann_json::nlohmann_json)
