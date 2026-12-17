# Small helpers for the target boilerplate the executables share.

# The Vulkan loader every Vulkan target links: on Linux the system loader (vcpkg's debug
# loader crashes with the system ICDs), elsewhere the SDK's Vulkan::Vulkan.
if(UNIX)
    set(BHR_SYSTEM_LIB_DIRS /usr/lib64 /usr/lib)
    if(CMAKE_LIBRARY_ARCHITECTURE)
        list(PREPEND BHR_SYSTEM_LIB_DIRS "/usr/lib/${CMAKE_LIBRARY_ARCHITECTURE}")
    endif()
    find_library(BHR_SYSTEM_VULKAN_LIB vulkan PATHS ${BHR_SYSTEM_LIB_DIRS} NO_DEFAULT_PATH)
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
            BUILD_RPATH   "${BHR_SYSTEM_LIB_DIRS}"
            INSTALL_RPATH "${BHR_SYSTEM_LIB_DIRS}"
        )
    endif()
endfunction()

# All executables share the runtime directory and a single staging step.
function(bhr_copy_shaders target)
    if(TARGET ShadersCopy)
        add_dependencies(${target} ShadersCopy)
    endif()
endfunction()
