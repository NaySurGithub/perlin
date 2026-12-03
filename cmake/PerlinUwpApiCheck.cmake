# Compile the SDK regression with the actual WindowsStore compiler before
# starting the expensive game build. This is an object target, not a second
# application or a dependency source patch.
set(_dispatch_test "${PERLIN_API_DIR}/tests/host_dispatch_test.cpp")
if(NOT EXISTS "${_dispatch_test}")
    message(FATAL_ERROR "Xbox requires the updated perlin-api host dispatch fix. Update perlin-api first, or select the fixed checkout with PERLIN_API_SOURCE_DIR.")
endif()
add_library(perlin_uwp_api_check OBJECT EXCLUDE_FROM_ALL "${_dispatch_test}")
target_link_libraries(perlin_uwp_api_check PRIVATE perlin::api)
unset(_dispatch_test)
