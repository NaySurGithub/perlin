if(TARGET jsonui::jsonui)
    return()
endif()

set(PERLIN_JSONUI_DIR "" CACHE PATH "Optional local jsonui checkout")
set(PERLIN_JSONUI_REF "main" CACHE STRING "Upstream jsonui branch, tag or commit SHA")
set(JSONUI_BUILD_TESTS OFF)
set(JSONUI_BUILD_TOOLS OFF)
set(JSONUI_BUILD_WEB_PREVIEW OFF)

if(PERLIN_JSONUI_DIR)
    if(NOT EXISTS "${PERLIN_JSONUI_DIR}/CMakeLists.txt")
        message(FATAL_ERROR "jsonui checkout not found: ${PERLIN_JSONUI_DIR}")
    endif()
    add_subdirectory("${PERLIN_JSONUI_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/jsonui" EXCLUDE_FROM_ALL)
else()
    include(FetchContent)
    if(NOT PERLIN_JSONUI_REF)
        set(PERLIN_JSONUI_REF "main")
    endif()
    FetchContent_Declare(perlin_jsonui
        GIT_REPOSITORY https://github.com/theperlinproject/jsonui.git
        GIT_TAG "${PERLIN_JSONUI_REF}")
    FetchContent_MakeAvailable(perlin_jsonui)
endif()

if(NOT TARGET jsonui::jsonui)
    message(FATAL_ERROR "The jsonui checkout does not provide jsonui::jsonui")
endif()
