add_library(Universe STATIC
    Generator.cpp
    NearStars.cpp
    ObjectId.cpp
    ActiveSet.cpp
)
target_include_directories(Universe PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(Universe PUBLIC
    Utils
)
