# The full-quality tile tracer (TileRenderer) and the GPU side of the traced body
# (TracedBodyGpu: its uniform buffer and mesh BVH buffers).
add_library(Trace STATIC
    TracedBodyGpu.cpp
    TileRenderer.cpp
)
target_include_directories(Trace PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)

# TileRenderer needs SkyRenderer (cubemap binding). FlatSpace is static so
# the forward dep doesn't create a cycle.
target_link_libraries(Trace PUBLIC Utils Renderer Scene FlatSpace Assets BlackHole)
