add_library(Utils STATIC
    Log.cpp
    PixelConversion.cpp
    FileIO.cpp
    ThreadPool.cpp
)
target_include_directories(Utils PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(Utils PUBLIC
    fmt::fmt
    spdlog::spdlog
    glm::glm
    Threads::Threads
)
target_compile_definitions(Utils PUBLIC
    GLM_FORCE_DEPTH_ZERO_TO_ONE
    GLM_FORCE_RADIANS
)

if(BHR_SIMD)
    bhr_highway_source(Utils PixelConversion.cpp)
    set_property(SOURCE PixelConversion.cpp APPEND PROPERTY COMPILE_DEFINITIONS BHR_SIMD=1)
endif()
