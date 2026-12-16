add_library(View STATIC
    Camera.cpp
)
target_include_directories(View PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)

target_link_libraries(View PUBLIC Utils)
