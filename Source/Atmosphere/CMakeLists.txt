# Atmosphere - the planet atmosphere parameter model (AtmosphereDesc to per-wavelength
# coefficients, presets, reduction to three bins) and the double-precision spectral
# reference (transmittance, single scattering, Monte Carlo of all orders). CPU only.
add_library(Atmosphere STATIC
    AtmoMath.cpp
    AtmoProfile.cpp
    AtmoReference.cpp
    AtmoMonteCarlo.cpp
    SpectralData.cpp
    Derive.cpp
    Presets.cpp
    BinReduce.cpp
)
target_include_directories(Atmosphere PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(Atmosphere PUBLIC
    Utils
)
