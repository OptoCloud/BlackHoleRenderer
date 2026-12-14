add_library(Physics STATIC
    Geodesic.cpp
)
target_include_directories(Physics PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(Physics PUBLIC
    Utils
)

