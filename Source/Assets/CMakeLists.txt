add_library(Assets STATIC
    ImageLoader.cpp
    ExrWriter.cpp
    ExrReader.cpp     # every part, channel and attribute; the flat golden view
    RenderExr.cpp     # the full render's EXR layout (beauty + data parts)
    GoldenCompare.cpp # statistical per-channel image compare, derived tolerances
    GoldenJson.cpp    # tolerance files
    ImageWriter.cpp   # the one stb_image_write implementation (PNG output for the tools)
    MeshBvh.cpp
    # Display-referred picture export (PNG 16, TIFF, JPEG XL, AVIF) with colour spaces.
    ColorSpace.cpp
    IccProfile.cpp
    ImageWrite.cpp
    ImageWritePng.cpp
    ImageWriteTiff.cpp
    ImageWriteJxl.cpp
    ImageReadBack.cpp
    TiffMemory.cpp
)
target_include_directories(Assets PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
# PostProcessCore/OutputDither.h (header only) includes Post/PostDither.hlsli from Shaders/.
target_include_directories(Assets PRIVATE ${PROJECT_SOURCE_DIR}/Shaders)

target_include_directories(Assets PRIVATE ${Stb_INCLUDE_DIR})
target_link_libraries(Assets PUBLIC Utils OpenEXR::OpenEXR)
target_link_libraries(Assets PRIVATE fmt::fmt)

# Mesh import (MeshBvh.cpp): tinygltf is header-only in vcpkg and parses with nlohmann-json.
find_path(TINYGLTF_INCLUDE_DIRS "tiny_gltf.h")
target_include_directories(Assets PRIVATE ${TINYGLTF_INCLUDE_DIRS})
target_link_libraries(Assets PRIVATE nlohmann_json::nlohmann_json)

# Picture export codecs (ImageWrite*.cpp, ImageReadBack.cpp).
find_package(PNG REQUIRED)
find_package(TIFF REQUIRED)
target_link_libraries(Assets PRIVATE PNG::PNG TIFF::TIFF)

# JPEG XL: vcpkg's libjxl installs pkg-config files only, no CMake package. Linux (static
# triplet) takes the --static link line from pkg-config (highway, brotli, lcms2, jxl_cms);
# Windows (DLLs, usually no pkg-config) links the two import libraries.
find_package(PkgConfig QUIET)
if(PKG_CONFIG_FOUND AND NOT WIN32)
    pkg_check_modules(BHR_JXL REQUIRED libjxl libjxl_threads)
    target_include_directories(Assets PRIVATE ${BHR_JXL_STATIC_INCLUDE_DIRS})
    target_link_libraries(Assets PRIVATE ${BHR_JXL_STATIC_LDFLAGS})
else()
    find_path(BHR_JXL_INCLUDE_DIR jxl/encode.h REQUIRED)
    find_library(BHR_JXL_LIBRARY NAMES jxl REQUIRED)
    find_library(BHR_JXL_THREADS_LIBRARY NAMES jxl_threads REQUIRED)
    target_include_directories(Assets PRIVATE ${BHR_JXL_INCLUDE_DIR})
    target_link_libraries(Assets PRIVATE ${BHR_JXL_THREADS_LIBRARY} ${BHR_JXL_LIBRARY})
endif()

# AVIF (libavif + aom) is optional: aom makes the first dependency build much longer.
# Enable both the vcpkg feature and the code: -DVCPKG_MANIFEST_FEATURES=avif -DBHR_EXPORT_AVIF=ON
# (the "avif" configure preset sets both).
option(BHR_EXPORT_AVIF "AVIF picture export through libavif + aom (long first dependency build)" OFF)
if(BHR_EXPORT_AVIF)
    find_package(libavif CONFIG REQUIRED)
    target_sources(Assets PRIVATE ImageWriteAvif.cpp)
    target_link_libraries(Assets PRIVATE avif)
    target_compile_definitions(Assets PUBLIC BHR_EXPORT_AVIF)
endif()
