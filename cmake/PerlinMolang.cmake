if(TARGET molang::molang)
    return()
endif()

set(PERLIN_MOLANG_DIR "" CACHE PATH "Optional local molang checkout for development")
# Release builds use a fixed tag so dependency revisions are reproducible.
set(PERLIN_MOLANG_REF "v0.1.0" CACHE STRING "Upstream molang tag or commit SHA")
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
        message(FATAL_ERROR "PERLIN_MOLANG_REF must name a molang tag or commit")
    endif()
    FetchContent_Declare(perlin_molang
        GIT_REPOSITORY https://github.com/theperlinproject/molang.git
        GIT_TAG "${PERLIN_MOLANG_REF}"
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(perlin_molang)
endif()

if(NOT TARGET molang::molang)
    message(FATAL_ERROR "The molang checkout does not provide molang::molang")
endif()
