add_library(FlatSpace STATIC
    SkyRenderer.cpp
    SkyTracePass.cpp
)
target_include_directories(FlatSpace PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)

target_link_libraries(FlatSpace PUBLIC Utils Renderer Scene Assets Sky)
