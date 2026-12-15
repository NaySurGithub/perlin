include_guard(GLOBAL)

function(perlin_configure_gnu_lto target)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        return()
    endif()
    # GCC's automatic LTRANS worker count can consume the entire ARM64 runner's
    # memory when the client, embedded server, and shader compiler link together.
    # Limit worker concurrency, not optimisation level or partitioning.
    set(_default_jobs 0)
    if(PERLIN_TARGET_ARM64)
        set(_default_jobs 2)
    endif()
    set(PERLIN_GNU_LTO_JOBS "${_default_jobs}" CACHE STRING
        "Maximum GNU LTO workers at the final Linux link (0 = compiler default)")
    if(NOT PERLIN_GNU_LTO_JOBS MATCHES "^(0|[1-9][0-9]*)$")
        message(FATAL_ERROR "PERLIN_GNU_LTO_JOBS must be a nonnegative integer")
    endif()
    if(PERLIN_GNU_LTO_JOBS GREATER 0)
        # CMake's IPO flags precede target link options, so this overrides -flto=auto.
        target_link_options(${target} PRIVATE "$<$<CONFIG:Release>:-flto=${PERLIN_GNU_LTO_JOBS}>")
        include(CheckLinkerFlag)
        check_linker_flag(CXX "LINKER:--no-keep-memory" PERLIN_LINKER_NO_KEEP_MEMORY)
        if(PERLIN_LINKER_NO_KEEP_MEMORY)
            target_link_options(${target} PRIVATE "$<$<CONFIG:Release>:LINKER:--no-keep-memory>")
        endif()
        message(STATUS "Perlin: GNU Release LTO limited to ${PERLIN_GNU_LTO_JOBS} workers")
    endif()
endfunction()
