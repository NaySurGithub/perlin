# Runtime Java shader compilation can use the same DXC SDK that builds
# Perlin's bundled DXIL shaders. Keep the system FXC compiler as fallback.
option(PERLIN_BUNDLE_RUNTIME_DXC "Bundle DXC and DXIL validator for optional SM6 shader-pack compilation" ON)
if(PERLIN_BUNDLE_RUNTIME_DXC AND WIN32 AND MSVC AND CONDUIT_D3D12 AND NOT PERLIN_UWP AND NOT PERLIN_TARGET_ARM64 AND PERLIN_DXC_LIBS)
    find_path(PERLIN_RUNTIME_DXC_INCLUDE dxcapi.h HINTS
        "${PERLIN_DXC_LIBS}/../../inc" "${dxc_SOURCE_DIR}/inc" NO_DEFAULT_PATH)
    if(PERLIN_RUNTIME_DXC_INCLUDE AND EXISTS "${PERLIN_DXC_LIBS}/dxcompiler.dll" AND
       EXISTS "${PERLIN_DXC_LIBS}/dxil.dll")
        target_include_directories(perlin_gpu PRIVATE "${PERLIN_RUNTIME_DXC_INCLUDE}")
        target_compile_definitions(perlin_gpu PRIVATE PERLIN_RUNTIME_DXC=1)
        set(PERLIN_RUNTIME_DXC_FILES "${PERLIN_DXC_LIBS}/dxcompiler.dll" "${PERLIN_DXC_LIBS}/dxil.dll")
        add_custom_command(TARGET Perlin POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${PERLIN_RUNTIME_DXC_FILES} "$<TARGET_FILE_DIR:Perlin>"
            VERBATIM)
        install(FILES ${PERLIN_RUNTIME_DXC_FILES} DESTINATION .)
        foreach(_notice LICENSE-MS.txt LICENSE-MIT.txt LICENSE.TXT ThirdPartyNotices.txt)
            if(EXISTS "${PERLIN_DXC_LIBS}/../../${_notice}")
                install(FILES "${PERLIN_DXC_LIBS}/../../${_notice}" DESTINATION licenses/dxc)
            endif()
        endforeach()
        message(STATUS "Perlin: runtime DXC enabled for Direct3D 12 Java shaders")
    endif()
endif()
