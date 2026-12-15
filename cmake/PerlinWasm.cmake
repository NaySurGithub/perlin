if(PERLIN_WASM3)
CPMAddPackage(NAME wasm3 GITHUB_REPOSITORY wasm3/wasm3 GIT_TAG 28ecb9af6d2040e474a70f7cb7f43666740141fb DOWNLOAD_ONLY YES)
set(WASM3_CORE_SOURCES m3_bind.c m3_code.c m3_compile.c m3_core.c m3_env.c m3_exec.c m3_function.c m3_info.c m3_module.c m3_parse.c m3_validate.c)
list(TRANSFORM WASM3_CORE_SOURCES PREPEND "${wasm3_SOURCE_DIR}/source/")
add_library(wasm3_core STATIC ${WASM3_CORE_SOURCES})
target_include_directories(wasm3_core PUBLIC "${wasm3_SOURCE_DIR}/source")
target_compile_definitions(wasm3_core PRIVATE d_m3HasTracer=0)
if(PERLIN_NEW_BSD)
    target_compile_definitions(wasm3_core PRIVATE d_m3GuardedMemory=0
        d_m3HasThreadStackProbe=1 d_m3MaxNativeStack=262144)
    find_package(Threads REQUIRED)
    target_link_libraries(wasm3_core PUBLIC Threads::Threads)
    if(PERLIN_OPENBSD)
        # OpenBSD has pthread_stackseg_np, not pthread_getattr_np. The include is
        # scoped to the one upstream TU using these calls, and never remaps a stack.
        set_property(SOURCE "${wasm3_SOURCE_DIR}/source/m3_core.c" APPEND PROPERTY COMPILE_OPTIONS
            -include "${CMAKE_CURRENT_LIST_DIR}/wasm3/OpenBsdStack.h")
    endif()
endif()
# GCC before 15 cannot promise mandatory tail calls. Use the checked dispatch
# fallback on NetBSD with that compiler, as on Android ARM32.
set(_perlin_wasm_checked_dispatch OFF)
if(PERLIN_ANDROID_ARM32 OR (PERLIN_NETBSD AND CMAKE_C_COMPILER_ID STREQUAL "GNU" AND CMAKE_C_COMPILER_VERSION VERSION_LESS 15))
    set(_perlin_wasm_checked_dispatch ON)
endif()
if(PERLIN_ANDROID_ARM32)
    # Avoid a multi-GiB reservation on an ILP32 process. These are per-memory
    # limits; loading many plugins can still exhaust the process address space.
    target_compile_definitions(wasm3_core PRIVATE d_m3GuardedMemory=0
        d_m3MaxLinearMemoryPages=4096 d_m3MaxNativeStack=524288)
endif()
if(_perlin_wasm_checked_dispatch)
    target_compile_definitions(wasm3_core PRIVATE M3_HAS_TAIL_CALL=0 d_m3CanTailCall=0 d_m3PreloadNextOp=0)
    # LLVM/NDK ARMv7 cannot lower all of wasm3's mandatory tail calls.
    # Preserve ordinary sibling-call optimisation, but check the native stack
    # at opcode dispatch and iterate constant expressions with no runtime.
    # No edits to the fetched dependency and no change to other architectures.
    target_sources(wasm3_core PRIVATE "${CMAKE_CURRENT_LIST_DIR}/wasm3/Arm32Dispatch.c")
    # Include only in the opcode/entry translation units. Forcing it into
    # m3_core.c would precede that file's libc feature-test macros.
    set_property(SOURCE "${wasm3_SOURCE_DIR}/source/m3_compile.c"
        "${wasm3_SOURCE_DIR}/source/m3_env.c" APPEND PROPERTY COMPILE_OPTIONS
        -include "${CMAKE_CURRENT_LIST_DIR}/wasm3/Arm32Dispatch.h")
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "FreeBSD")
    target_compile_definitions(wasm3_core PRIVATE MAP_NORESERVE=0)
endif()
if(EMSCRIPTEN)
    target_compile_options(wasm3_core PRIVATE -w -mtail-call)
elseif(NOT MSVC)
    target_compile_options(wasm3_core PRIVATE -w)
endif()
set_target_properties(wasm3_core PROPERTIES POSITION_INDEPENDENT_CODE ON C_STANDARD 11)
set(PERLIN_WASM_ENGINE wasm3_core)
else()
CPMAddPackage(NAME wasmedge GITHUB_REPOSITORY WasmEdge/WasmEdge GIT_TAG 0.18.0 DOWNLOAD_ONLY YES)

set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(WASMEDGE_BUILD_SHARED_LIB OFF CACHE BOOL "" FORCE)
set(WASMEDGE_BUILD_STATIC_LIB OFF CACHE BOOL "" FORCE)
set(WASMEDGE_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(WASMEDGE_BUILD_PLUGINS OFF CACHE BOOL "" FORCE)
set(WASMEDGE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(WASMEDGE_BUILD_EXAMPLE OFF CACHE BOOL "" FORCE)
set(WASMEDGE_USE_LLVM OFF CACHE BOOL "" FORCE)
if(ANDROID OR NOT PERLIN_LTO)
    set(WASMEDGE_FORCE_DISABLE_LTO ON CACHE BOOL "" FORCE)
else()
    set(WASMEDGE_FORCE_DISABLE_LTO OFF CACHE BOOL "" FORCE)
endif()
set(WASMEDGE_PLUGIN_WASI_LOGGING OFF CACHE BOOL "" FORCE)
get_property(perlin_job_pools GLOBAL PROPERTY JOB_POOLS)
if(NOT perlin_job_pools MATCHES "(^|;)link=")
    set_property(GLOBAL APPEND PROPERTY JOB_POOLS link=2)
endif()
add_subdirectory("${wasmedge_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/_deps/wasmedge-build" EXCLUDE_FROM_ALL)
function(perlin_quiet_targets dir)
    get_property(targets DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(t IN LISTS targets)
        get_target_property(type ${t} TYPE)
        if(NOT type STREQUAL "INTERFACE_LIBRARY" AND NOT type STREQUAL "UTILITY")
            if(WIN32)
                set_property(TARGET ${t} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
            endif()
            if(MSVC)
                target_compile_options(${t} PRIVATE /WX- /W0)
            else()
                target_compile_options(${t} PRIVATE -Wno-error -w)
            endif()
        endif()
    endforeach()
    get_property(subdirs DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
    foreach(d IN LISTS subdirs)
        perlin_quiet_targets("${d}")
    endforeach()
endfunction()
perlin_quiet_targets("${wasmedge_SOURCE_DIR}")
add_library(perlin_wasmedge STATIC
    "${wasmedge_SOURCE_DIR}/lib/api/wasmedge.cpp"
    ${PERLIN_API_HOST_WASMEDGE_STOP_SOURCES})
target_compile_definitions(perlin_wasmedge PUBLIC WASMEDGE_COMPILE_LIBRARY)
target_include_directories(perlin_wasmedge PUBLIC
    "${CMAKE_BINARY_DIR}/_deps/wasmedge-build/include/api"
    "${wasmedge_SOURCE_DIR}/include/api")
target_link_libraries(perlin_wasmedge PUBLIC wasmedgeVM wasmedgeDriver)
set_target_properties(perlin_wasmedge PROPERTIES CXX_STANDARD 17 CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(perlin_wasmedge PRIVATE /utf-8 /bigobj /W0)
else()
    target_compile_options(perlin_wasmedge PRIVATE -w)
endif()
set(PERLIN_WASM_ENGINE perlin_wasmedge)
endif()
