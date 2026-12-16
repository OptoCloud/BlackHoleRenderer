add_library(Progressive STATIC
    SparseRenderer.cpp
)
target_include_directories(Progressive PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)

# Progressive depends on Trace (for the traced body UBO) and FlatSpace
# (for SkyRenderer cubemap + sampler). Both are already linked as static libs.
target_link_libraries(Progressive PUBLIC
    Utils
    Renderer
    Scene
    Trace
    FlatSpace
)
