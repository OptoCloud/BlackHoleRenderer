add_library(Platform STATIC
    Window.cpp
    Timer.cpp
)
target_include_directories(Platform PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(Platform PUBLIC Utils glfw)
