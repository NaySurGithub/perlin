# C++/CX only belongs to the UWP SDL dependency. Its PCH uses the same
# target standard as the actual SDL sources. Disable /GL for these targets
# so the C++/CX objects and ordinary C++23 game objects link normally.
function(perlin_configure_uwp_sdl)
    if(NOT TARGET SDL3-shared)
        message(FATAL_ERROR "UWP SDL3-shared target is missing")
    endif()
    foreach(t SDL3-shared SDL3-static SDL3_test SDL_uclibc)
        if(TARGET ${t})
            set_target_properties(${t} PROPERTIES
                CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
                INTERPROCEDURAL_OPTIMIZATION OFF INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF)
        endif()
    endforeach()
endfunction()
