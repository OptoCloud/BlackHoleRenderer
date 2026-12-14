add_library(BlackHole STATIC
    BlackHoleRenderer.cpp
    TileRenderer.cpp
)
target_include_directories(BlackHole PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)

# TileRenderer needs SkyRenderer (cubemap binding). FlatSpace is static so
# the forward dep doesn't create a cycle.
target_link_libraries(BlackHole PUBLIC Utils Renderer Scene FlatSpace Assets)

