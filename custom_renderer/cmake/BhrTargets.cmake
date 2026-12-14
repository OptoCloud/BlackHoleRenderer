# Small helpers for the target boilerplate the executables share.

# The Vulkan loader every Vulkan target links: on Linux the system loader (vcpkg's debug
# loader crashes with the system ICDs), elsewhere the SDK's Vulkan::Vulkan.
if(UNIX)
    find_library(BHR_SYSTEM_VULKAN_LIB vulkan PATHS /usr/lib64 /usr/lib NO_DEFAULT_PATH)
endif()
if(BHR_SYSTEM_VULKAN_LIB)
    set(BHR_VULKAN_LIB ${BHR_SYSTEM_VULKAN_LIB})
else()
    set(BHR_VULKAN_LIB Vulkan::Vulkan)
endif()

# A windowed Vulkan executable: on Linux, find the system Vulkan loader before vcpkg's.
function(bhr_vulkan_executable target)
    if(UNIX)
        set_target_properties(${target} PROPERTIES
            BUILD_RPATH   "/usr/lib64;/usr/lib"
            INSTALL_RPATH "/usr/lib64;/usr/lib"
        )
    endif()
endfunction()

# Build the shaders before `target`, then mirror the build's Shaders/ directory next to
# its executable (every executable shares bin/<config>).
function(bhr_copy_shaders target)
    add_dependencies(${target} Shaders)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_BINARY_DIR}/Shaders" "$<TARGET_FILE_DIR:${target}>/Shaders"
        COMMENT "Copying compiled shaders next to ${target}"
    )
endfunction()
