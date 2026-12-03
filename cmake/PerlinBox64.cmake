# A private Linux userspace translator. Do not add Box64 as a subdirectory:
# its C/ASM flags and system install rules must not leak into Perlin.
include_guard(GLOBAL)

set(_box64_backend "")
string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" _box64_arch)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT ANDROID AND NOT EMSCRIPTEN AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    if(_box64_arch MATCHES "^(aarch64|arm64)$")
        set(_box64_backend ARM64)
    elseif(_box64_arch STREQUAL "riscv64")
        set(_box64_backend RV64)
    elseif(_box64_arch MATCHES "^(loongarch64|loong64)$")
        set(_box64_backend LARCH64)
    endif()
endif()
set(_box64_default OFF)
if(_box64_backend AND NOT CMAKE_CROSSCOMPILING)
    include(CheckCSourceCompiles)
    check_c_source_compiles("#include <features.h>
#ifndef __GLIBC__
#error Box64 needs a glibc userspace
#endif
int main(void) { return 0; }" PERLIN_BOX64_GLIBC)
    if(PERLIN_BOX64_GLIBC)
        set(_box64_default ON)
    endif()
endif()
option(PERLIN_BUNDLE_BOX64 "Build and install the private BDS Box64 runtime on supported Linux hosts" ${_box64_default})
set(PERLIN_BOX64_TAG "v0.4.4" CACHE STRING "Pinned Box64 release")
set(PERLIN_BOX64_SOURCE_DIR "" CACHE PATH "Optional local Box64 source tree (copied into private build tree)")
set(PERLIN_BOX64_GUEST_DIR "" CACHE PATH "Optional staged x86-64 guest runtime: guest-libs and licenses subdirectories")
set(PERLIN_BOX64_JOBS 4 CACHE STRING "Maximum parallel compiler jobs for Box64")
if(NOT PERLIN_BUNDLE_BOX64)
    return()
endif()
if(NOT _box64_backend)
    message(FATAL_ERROR "PERLIN_BUNDLE_BOX64 is supported on native 64-bit ARM, RISC-V and LoongArch Linux only")
endif()
if(CMAKE_CROSSCOMPILING)
    message(FATAL_ERROR "Build Box64 on the target architecture; the private runtime currently uses a native GCC build")
endif()
if(NOT PERLIN_BOX64_GLIBC)
    message(FATAL_ERROR "The private Box64 runtime requires a glibc Linux userspace")
endif()
find_program(PERLIN_BOX64_GCC NAMES gcc REQUIRED)
if(NOT PERLIN_BOX64_JOBS MATCHES "^[1-9][0-9]*$")
    message(FATAL_ERROR "PERLIN_BOX64_JOBS must be a positive integer")
endif()
if(PERLIN_BOX64_SOURCE_DIR)
    get_filename_component(_box64_src "${PERLIN_BOX64_SOURCE_DIR}" ABSOLUTE)
else()
    # CPM caches the upstream source across CI runs; the build gets its own copy
    # because Box64 generates some headers in its source tree.
    CPMAddPackage(NAME box64 GITHUB_REPOSITORY ptitSeb/box64 GIT_TAG "${PERLIN_BOX64_TAG}"
        GIT_SHALLOW TRUE DOWNLOAD_ONLY YES)
    set(_box64_src "${box64_SOURCE_DIR}")
endif()
if(NOT EXISTS "${_box64_src}/CMakeLists.txt" OR NOT EXISTS "${_box64_src}/LICENSE")
    message(FATAL_ERROR "Invalid Box64 source tree: ${_box64_src}")
endif()
if(PERLIN_BOX64_GUEST_DIR)
    get_filename_component(PERLIN_BOX64_GUEST_DIR "${PERLIN_BOX64_GUEST_DIR}" ABSOLUTE)
    foreach(_lib libstdc++.so.6 libgcc_s.so.1)
        if(NOT EXISTS "${PERLIN_BOX64_GUEST_DIR}/guest-libs/${_lib}")
            message(FATAL_ERROR "Missing x86-64 guest library: ${_lib}")
        endif()
    endforeach()
    if(NOT EXISTS "${PERLIN_BOX64_GUEST_DIR}/licenses/guest-packages.txt")
        message(FATAL_ERROR "Guest runtime must include its license and source provenance")
    endif()
else()
    message(STATUS "Perlin: Box64 will be bundled; guest libraries are not staged. Use tools/ci/stage_box64_guest.sh or supply a licensed guest runtime for release packages.")
endif()

include(ExternalProject)
set(_box64_prefix "${CMAKE_CURRENT_BINARY_DIR}/private-box64")
set(_box64_stage "${_box64_prefix}/runtime")
# Copy only into the private build tree. Never install Box64 into /usr or /etc,
# register binfmt_misc, or run upstream install hooks.
ExternalProject_Add(perlin_box64_build
    PREFIX "${_box64_prefix}"
    SOURCE_DIR "${_box64_prefix}/source"
    BINARY_DIR "${_box64_prefix}/build"
    DOWNLOAD_COMMAND "${CMAKE_COMMAND}" -E copy_directory "${_box64_src}" <SOURCE_DIR>
    UPDATE_COMMAND ""
    PATCH_COMMAND ""
    CMAKE_GENERATOR "Unix Makefiles"
    CMAKE_ARGS
        "-DCMAKE_BUILD_TYPE=Release"
        "-DCMAKE_C_COMPILER=${PERLIN_BOX64_GCC}"
        "-DCMAKE_ASM_COMPILER=${PERLIN_BOX64_GCC}"
        "-DCMAKE_C_COMPILER_LAUNCHER=${CMAKE_C_COMPILER_LAUNCHER}"
        "-DPython3_EXECUTABLE=${Python3_EXECUTABLE}"
        "-D${_box64_backend}=ON"
        -DNOGIT=ON -DBOX32=OFF -DHAVE_TRACE=OFF -DNO_CONF_INSTALL=ON -DNO_LIB_INSTALL=ON
    BUILD_COMMAND "${CMAKE_COMMAND}" --build <BINARY_DIR> --target box64 --parallel "${PERLIN_BOX64_JOBS}"
    BUILD_BYPRODUCTS "${_box64_prefix}/build/box64"
    INSTALL_COMMAND "${CMAKE_COMMAND}" -E true
    EXCLUDE_FROM_ALL TRUE)
# Re-stage on every explicit build (including when the optional guest files
# change), and keep the stage independent of CMAKE_INSTALL_PREFIX.
add_custom_target(perlin_bds_runtime
    COMMAND "${CMAKE_COMMAND}"
        "-DBOX64_BINARY=${_box64_prefix}/build/box64"
        "-DBOX64_LICENSE=${_box64_src}/LICENSE"
        "-DBOX64_RELEASE=${PERLIN_BOX64_TAG}"
        "-DBOX64_GUEST_DIR=${PERLIN_BOX64_GUEST_DIR}"
        "-DBOX64_STAGE=${_box64_stage}"
        -P "${CMAKE_CURRENT_LIST_DIR}/StageBox64.cmake"
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "$<TARGET_FILE_DIR:Perlin>/bds-runtime"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${_box64_stage}" "$<TARGET_FILE_DIR:Perlin>/bds-runtime"
    DEPENDS perlin_box64_build
    VERBATIM)
add_dependencies(Perlin perlin_bds_runtime)
install(DIRECTORY "${_box64_stage}/" DESTINATION bds-runtime USE_SOURCE_PERMISSIONS)
message(STATUS "Perlin: private Box64 ${PERLIN_BOX64_TAG} (${_box64_backend}) enabled")
