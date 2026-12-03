include_guard(GLOBAL)

# Select from the NDK target ABI, never from the build host (typically x86-64).
set(PERLIN_ANDROID_ARM32 OFF)
if(ANDROID)
    if(ANDROID_ABI STREQUAL "armeabi-v7a")
        if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
            message(FATAL_ERROR "armeabi-v7a must use a 32-bit NDK toolchain")
        endif()
        set(PERLIN_ANDROID_ARM32 ON)
        set(PERLIN_ANDROID_UPDATE_ASSET "Perlin-android-arm32.apk")
        # Conduit's current Vulkan backend assumes pointer-sized native resource
        # handles. Vulkan non-dispatchable handles are uint64_t on ILP32. Do not
        # truncate those handles or force a different Vulkan ABI to make it build.
        set(CONDUIT_VULKAN OFF CACHE BOOL "ARMv7 uses the GLES backend" FORCE)
        set(CONDUIT_GLES ON CACHE BOOL "ARMv7 OpenGL ES backend" FORCE)
        set(CONDUIT_STREAMLINE OFF CACHE BOOL "Not available on ARMv7" FORCE)
        message(STATUS "Perlin Android: armeabi-v7a, GLES, wasm3, separate ARM32 update asset")
    elseif(ANDROID_ABI STREQUAL "arm64-v8a")
        if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
            message(FATAL_ERROR "arm64-v8a must use a 64-bit NDK toolchain")
        endif()
        set(PERLIN_ANDROID_UPDATE_ASSET "Perlin.apk")
    else()
        message(FATAL_ERROR "Unsupported Android ABI '${ANDROID_ABI}'; use arm64-v8a or armeabi-v7a")
    endif()
endif()
