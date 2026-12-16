add_library(Utils STATIC
    Log.cpp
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
