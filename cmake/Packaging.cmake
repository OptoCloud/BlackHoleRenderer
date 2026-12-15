# `cmake --install` and `cpack`: the renderer and the PostProcessor CLI with the files they
# load at run time. Flat layout, because both load Shaders/ and Assets/ relative to the
# working directory.

install(TARGETS BlackHoleRenderer PostProcessor RUNTIME DESTINATION .)
if(WIN32)
    # The vcpkg DLLs the two executables load. The Vulkan loader and the OS DLLs come
    # from the system (the GPU driver installs vulkan-1.dll).
    install(TARGETS BlackHoleRenderer PostProcessor
        RUNTIME_DEPENDENCIES
            DIRECTORIES "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin"
            PRE_EXCLUDE_REGEXES "^api-ms-" "^ext-ms-" "^vulkan-1\\.dll$"
            POST_EXCLUDE_REGEXES ".*[Ss]ystem32/.*\\.dll$"
        RUNTIME DESTINATION .)
endif()
if(TARGET Shaders)
    install(DIRECTORY "${CMAKE_BINARY_DIR}/Shaders/" DESTINATION Shaders FILES_MATCHING PATTERN "*.spv")
endif()
install(DIRECTORY "${CMAKE_SOURCE_DIR}/Assets/Menu" DESTINATION Assets)
install(FILES "${CMAKE_SOURCE_DIR}/LICENSE" "${CMAKE_SOURCE_DIR}/README.md" DESTINATION .)

set(CPACK_PACKAGE_NAME BlackHoleRenderer)
set(CPACK_PACKAGE_VENDOR OptoCloud)
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Physically based Kerr black hole renderer")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_SOURCE_DIR}/LICENSE")
set(CPACK_PACKAGE_DIRECTORY "${CMAKE_BINARY_DIR}/package")
if(WIN32)
    set(CPACK_GENERATOR ZIP)
else()
    set(CPACK_GENERATOR TGZ)
endif()
include(CPack)
