# Header-only: the black hole's parameters (BlackHoleParams.h, its GPU layout
# GpuBlackHole) and the trace-unit cost model (UnitCosts.h). Pure CPU.
add_library(BlackHole INTERFACE)
target_include_directories(BlackHole INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(BlackHole INTERFACE Utils)
