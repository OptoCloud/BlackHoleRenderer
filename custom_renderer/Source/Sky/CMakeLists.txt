# Sky — procedural starfield cubemap generated in plain C++ to an in-memory
# texture, sampled by the shared BHR_HD trace (replaces the HLSL sky-gen path so
# the CUDA/CPU geodesic backend can sample the real starfield; PROGRESS Phase 6).
# Header-only sampler is BHR_HD; the generator (SkyGenCore.cpp) is host-only C++.
add_library(Sky STATIC
    SkyGenCore.cpp
)
target_include_directories(Sky PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(Sky PUBLIC
    Utils
)
