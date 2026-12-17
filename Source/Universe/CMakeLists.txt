add_library(Universe STATIC
    Generator.cpp
    PlanetSystem.cpp
    BodyTerrain.cpp
    Climate.cpp
    NearStars.cpp
    ObjectId.cpp
    ActiveSet.cpp
)
target_include_directories(Universe PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(Universe PUBLIC
    Utils
)

if(BHR_TERRAIN_SIMD)
    target_sources(Universe PRIVATE TerrainNoise.cpp)
    bhr_highway_source(Universe TerrainNoise.cpp)
    target_compile_definitions(Universe PRIVATE BHR_TERRAIN_SIMD=1)
endif()
