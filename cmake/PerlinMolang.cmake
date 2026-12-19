if(TARGET molang::molang)
    return()
endif()

set(PERLIN_MOLANG_DIR "" CACHE PATH "Optional local molang checkout for development")
set(PERLIN_MOLANG_REF "main" CACHE STRING "Upstream molang branch, tag or commit SHA")
set(MOLANG_BUILD_TESTS OFF)
set(MOLANG_BUILD_BENCHMARKS OFF)
set(MOLANG_INSTALL OFF)
set(MOLANG_BUILD_SHARED OFF)

if(PERLIN_MOLANG_DIR)
    if(NOT EXISTS "${PERLIN_MOLANG_DIR}/CMakeLists.txt")
        message(FATAL_ERROR "molang checkout not found: ${PERLIN_MOLANG_DIR}")
    endif()
    add_subdirectory("${PERLIN_MOLANG_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/molang" EXCLUDE_FROM_ALL)
else()
    include(FetchContent)
    if(NOT PERLIN_MOLANG_REF)
        set(PERLIN_MOLANG_REF "main")
    endif()
    FetchContent_Declare(perlin_molang
        GIT_REPOSITORY https://github.com/theperlinproject/molang.git
        GIT_TAG "${PERLIN_MOLANG_REF}")
    FetchContent_MakeAvailable(perlin_molang)
endif()

# molang checkouts from before the SIMD kernel split compile helpers shared with the scalar path
# inside the AVX-512 translation unit; the linker can keep those copies, which then crash CPUs
# without AVX-512 (0xC000001D, illegal instruction). Flag such a checkout loudly.
set(_perlin_molang_src "${PERLIN_MOLANG_DIR}")
if(NOT _perlin_molang_src AND DEFINED perlin_molang_SOURCE_DIR)
    set(_perlin_molang_src "${perlin_molang_SOURCE_DIR}")
endif()
if(_perlin_molang_src AND EXISTS "${_perlin_molang_src}/src/simd/Avx512.cpp" AND
   NOT EXISTS "${_perlin_molang_src}/src/OpCodes.hpp")
    message(WARNING "This molang checkout predates the SIMD kernel isolation fix: the built client can "
                    "crash with an illegal instruction on CPUs without AVX-512. Update molang main.")
endif()

if(NOT TARGET molang::molang)
    message(FATAL_ERROR "The molang checkout does not provide molang::molang")
endif()
