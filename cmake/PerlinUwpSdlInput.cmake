# The WinRT input changes are maintained in the SDL fork, not applied to
# downloaded dependencies. Check the contract without rewriting source files.
function(perlin_require_uwp_sdl_input source_dir)
    set(_instructions "Use the corrected theperlinproject/SDL3-uwp source (uwp-3.4.20 or a patched commit), or pass -DPERLIN_UWP_SDL_SOURCE_DIR=<corrected checkout>. Perlin no longer modifies SDL during configuration.")
    foreach(_spec IN ITEMS
        "src/video/winrt/SDL_winrtpointerinput.cpp|WINRT_ProcessMousePointerEvent|WINRT_ReleaseMouseButtons|IsHorizontalMouseWheel|args->MouseDelta.X|args->MouseDelta.Y"
        "src/video/winrt/SDL_winrtmouse.cpp|WINRT_RelativeMouseAvailable|CoreWindow::GetForCurrentThread|CoreCursorType::Custom|5000"
        "src/video/winrt/SDL_winrtkeyboard.cpp|down = true|down = false|rawcode, code, down"
        "src/core/winrt/SDL_winrtapp_direct3d.cpp|WINRT_RelativeMouseAvailable|WINRT_ReleaseMouseButtons|SDL_SCANCODE_AC_BACK, true|SDL_SCANCODE_AC_BACK, false")
        string(REPLACE "|" ";" _parts "${_spec}")
        list(POP_FRONT _parts _relative)
        set(_path "${source_dir}/${_relative}")
        if(NOT EXISTS "${_path}")
            message(FATAL_ERROR "SDL UWP input preflight: missing ${_path}. ${_instructions}")
        endif()
        file(READ "${_path}" _source)
        foreach(_feature IN LISTS _parts)
            string(FIND "${_source}" "${_feature}" _found)
            if(_found EQUAL -1)
                message(FATAL_ERROR "SDL UWP input preflight: ${_relative} lacks ${_feature}. ${_instructions}")
            endif()
        endforeach()
    endforeach()
    message(STATUS "SDL UWP input preflight passed (read-only): ${source_dir}")
endfunction()
