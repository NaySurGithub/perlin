# Only the compiler is linked, not Dawn's WebGPU implementation. Pin the
# compiler and its SPIR-V dependencies together to keep the shader ABI stable.
function(perlin_add_web_tint)
    if(TARGET perlin_web_tint)
        return()
    endif()
    CPMAddPackage(NAME PerlinTintDawn
        URL https://github.com/google/dawn/archive/988f1e952c3bb86898b24fd01f3ab8324307aebd.tar.gz DOWNLOAD_ONLY YES)
    CPMAddPackage(NAME PerlinTintHeaders
        URL https://github.com/KhronosGroup/SPIRV-Headers/archive/c8ad050fcb29e42a2f57d9f59e97488f465c436d.tar.gz DOWNLOAD_ONLY YES)
    CPMAddPackage(NAME PerlinTintTools
        URL https://github.com/KhronosGroup/SPIRV-Tools/archive/54fc95232ced45f39348c091f6f95545588e350a.tar.gz DOWNLOAD_ONLY YES)
    CPMAddPackage(NAME PerlinTintAbseil
        GIT_REPOSITORY https://chromium.googlesource.com/chromium/src/third_party/abseil-cpp
        GIT_TAG 04dc59d2c83238cb1fcb49083e5e416643a899ce GIT_SHALLOW NO DOWNLOAD_ONLY YES)
    set(SPIRV_HEADERS_SKIP_EXAMPLES ON CACHE BOOL "" FORCE)
    set(SPIRV_HEADERS_SKIP_INSTALL ON CACHE BOOL "" FORCE)
    set(SPIRV_SKIP_TESTS ON CACHE BOOL "" FORCE)
    set(SPIRV_SKIP_EXECUTABLES ON CACHE BOOL "" FORCE)
    set(SPIRV_WERROR OFF CACHE BOOL "" FORCE)
    set(SPIRV_TOOLS_BUILD_STATIC ON CACHE BOOL "" FORCE)
    set(SKIP_SPIRV_TOOLS_INSTALL ON CACHE BOOL "" FORCE)
    set(SPIRV_HEADER_DIR "${PerlinTintHeaders_SOURCE_DIR}" CACHE PATH "" FORCE)
    set(SPIRV-Headers_SOURCE_DIR "${PerlinTintHeaders_SOURCE_DIR}")
    if(NOT TARGET SPIRV-Headers)
        add_subdirectory("${PerlinTintHeaders_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/tint-spirv-headers" EXCLUDE_FROM_ALL SYSTEM)
    endif()
    if(NOT TARGET SPIRV-Tools)
        add_subdirectory("${PerlinTintTools_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/tint-spirv-tools" EXCLUDE_FROM_ALL SYSTEM)
    endif()
    foreach(flag IN ITEMS DAWN_ENABLE_D3D11 DAWN_ENABLE_D3D12 DAWN_ENABLE_METAL
        DAWN_ENABLE_NULL DAWN_ENABLE_WEBGPU_ON_WEBGPU DAWN_ENABLE_DESKTOP_GL
        DAWN_ENABLE_OPENGLES DAWN_ENABLE_VULKAN DAWN_ENABLE_SPIRV_VALIDATION
        DAWN_BUILD_SAMPLES DAWN_BUILD_TESTS DAWN_BUILD_BENCHMARKS DAWN_BUILD_PROTOBUF
        DAWN_BUILD_NODE_BINDINGS DAWN_USE_GLFW DAWN_USE_X11 DAWN_USE_WAYLAND
        DAWN_USE_WINDOWS_UI DAWN_ENABLE_INSTALL DAWN_BUILD_MONOLITHIC_LIBRARY
        DAWN_FETCH_DEPENDENCIES TINT_BUILD_CMD_TOOLS TINT_BUILD_TESTS
        TINT_BUILD_FUZZERS TINT_BUILD_BENCHMARKS TINT_BUILD_IR_BINARY
        TINT_BUILD_GLSL_WRITER TINT_BUILD_GLSL_VALIDATOR TINT_BUILD_HLSL_WRITER
        TINT_BUILD_MSL_WRITER TINT_BUILD_SPV_WRITER TINT_ENABLE_INSTALL
        TINT_BUILD_TINTD TINT_BUILD_SYNTAX_TREE_WRITER)
        set(${flag} OFF CACHE BOOL "Perlin Tint-only build" FORCE)
    endforeach()
    foreach(flag IN ITEMS TINT_BUILD_SPV_READER TINT_BUILD_WGSL_READER TINT_BUILD_WGSL_WRITER TINT_BUILD_AS_OTHER_OS)
        set(${flag} ON CACHE BOOL "Perlin Tint-only build" FORCE)
    endforeach()
    set(DAWN_ABSEIL_DIR "${PerlinTintAbseil_SOURCE_DIR}" CACHE PATH "" FORCE)
    set(DAWN_SPIRV_HEADERS_DIR "${PerlinTintHeaders_SOURCE_DIR}" CACHE PATH "" FORCE)
    set(DAWN_SPIRV_TOOLS_DIR "${PerlinTintTools_SOURCE_DIR}" CACHE PATH "" FORCE)
    # Dawn's CMake normally configures its emdawnwebgpu renderer even if all
    # backends are off. Skip that one block: Conduit owns the WebGPU bindings.
    # This exact, idempotent edit is guarded by the pinned Dawn revision.
    set(_dawn_cmake "${PerlinTintDawn_SOURCE_DIR}/CMakeLists.txt")
    file(READ "${_dawn_cmake}" _dawn_root)
    set(_guard "if (DAWN_ENABLE_D3D11 OR DAWN_ENABLE_D3D12 OR DAWN_ENABLE_METAL OR DAWN_ENABLE_NULL OR DAWN_ENABLE_DESKTOP_GL OR DAWN_ENABLE_OPENGLES OR DAWN_ENABLE_VULKAN OR EMSCRIPTEN)")
    set(_tint_guard "if (NOT PERLIN_TINT_ONLY AND (DAWN_ENABLE_D3D11 OR DAWN_ENABLE_D3D12 OR DAWN_ENABLE_METAL OR DAWN_ENABLE_NULL OR DAWN_ENABLE_DESKTOP_GL OR DAWN_ENABLE_OPENGLES OR DAWN_ENABLE_VULKAN OR EMSCRIPTEN))")
    string(FIND "${_dawn_root}" "${_tint_guard}" _patched)
    if(_patched EQUAL -1)
        string(FIND "${_dawn_root}" "${_guard}" _original)
        if(_original EQUAL -1)
            message(FATAL_ERROR "Pinned Dawn Tint-only CMake guard has changed")
        endif()
        string(REPLACE "${_guard}" "${_tint_guard}" _dawn_root "${_dawn_root}")
        file(WRITE "${_dawn_cmake}" "${_dawn_root}")
    endif()
    set(PERLIN_TINT_ONLY ON)
    add_subdirectory("${PerlinTintDawn_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/tint-dawn" EXCLUDE_FROM_ALL SYSTEM)
    set(_translator_dir "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../tools/web/shader-translator")
    add_library(perlin_web_tint STATIC "${_translator_dir}/TintTranslator.cpp" "${_translator_dir}/WgslResources.cpp")
    target_include_directories(perlin_web_tint PUBLIC "${_translator_dir}")
    target_compile_features(perlin_web_tint PRIVATE cxx_std_20)
    target_link_libraries(perlin_web_tint PRIVATE tint_api tint_lang_wgsl_reader perlin_spirv_cross)
    # Distribute the licenses of the libraries linked into index.wasm.
    set(_license_dir "${CMAKE_BINARY_DIR}/third-party-licenses")
    file(MAKE_DIRECTORY "${_license_dir}")
    foreach(dep IN ITEMS Dawn Headers Tools Abseil)
        configure_file("${PerlinTint${dep}_SOURCE_DIR}/LICENSE" "${_license_dir}/Tint-${dep}.txt" COPYONLY)
    endforeach()
endfunction()
