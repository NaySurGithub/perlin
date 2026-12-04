# SDL3 WinRT still carries several SDL2 input conventions. Keep these changes
# restricted to the pinned UWP fork. Each replacement checks its source context.
function(_perlin_uwp_replace variable old new)
    string(FIND "${${variable}}" "${old}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "SDL UWP source changed in ${path}: ${old}")
    endif()
    string(REPLACE "${old}" "${new}" updated "${${variable}}")
    set(${variable} "${updated}" PARENT_SCOPE)
endfunction()

function(perlin_patch_uwp_pointer_input source_dir)
    set(path "${source_dir}/src/video/winrt/SDL_winrtpointerinput.cpp")
    file(READ "${path}" source)
    string(REPLACE "\r\n" "\n" source "${source}")
    if(NOT source MATCHES "Perlin SDL3 pointer fix v2")
        # Accept a dependency cache already modified by the old Perlin patch.
        if(NOT source MATCHES "Perlin SDL3 pointer fix")
            string(REGEX REPLACE "SDL_assert\\(pressed == [01]\\);" "" source "${source}")
            foreach(old IN ITEMS 0 1 pressed)
                _perlin_uwp_replace(source
                    "SDL_SendMouseButton(0, window, SDL_DEFAULT_MOUSE_ID, ${old}, button);"
                    "if (button) SDL_SendMouseButton(0, window, SDL_DEFAULT_MOUSE_ID, button, pressed != 0);")
            endforeach()
            _perlin_uwp_replace(source "if (!window || WINRT_UsingRelativeMouseMode)" "if (!window)")
            _perlin_uwp_replace(source
                "SDL_SendMouseMotion(0, window, SDL_DEFAULT_MOUSE_ID, false, windowPoint.X, windowPoint.Y);"
                "if (!WINRT_UsingRelativeMouseMode) SDL_SendMouseMotion(0, window, SDL_DEFAULT_MOUSE_ID, false, windowPoint.X, windowPoint.Y);")
            _perlin_uwp_replace(source "Uint8 button, pressed;" "Uint8 button = 0, pressed = 0;")
        endif()
        # Publish the absolute position before button transitions, including a
        # click without preceding motion. Preserve raw motion in relative mode.
        _perlin_uwp_replace(source
            "WINRT_GetSDLButtonForPointerPoint(pointerPoint, &button, &pressed);"
            [=[if (!WINRT_UsingRelativeMouseMode) {
            const auto position = WINRT_TransformCursorPosition(window, pointerPoint->Position, TransformToSDLWindowSize);
            SDL_SendMouseMotion(0, window, SDL_DEFAULT_MOUSE_ID, false, position.X, position.Y);
        }
        WINRT_GetSDLButtonForPointerPoint(pointerPoint, &button, &pressed);]=])
        _perlin_uwp_replace(source [=[        if (WINRT_GetSDLButtonForPointerPoint(pointerPoint, &button, &pressed)) {
            if (button) SDL_SendMouseButton(0, window, SDL_DEFAULT_MOUSE_ID, button, pressed != 0);
        }
        if (!WINRT_UsingRelativeMouseMode) SDL_SendMouseMotion(0, window, SDL_DEFAULT_MOUSE_ID, false, windowPoint.X, windowPoint.Y);]=]
            [=[        if (!WINRT_UsingRelativeMouseMode) SDL_SendMouseMotion(0, window, SDL_DEFAULT_MOUSE_ID, false, windowPoint.X, windowPoint.Y);
        if (WINRT_GetSDLButtonForPointerPoint(pointerPoint, &button, &pressed)) {
            if (button) SDL_SendMouseButton(0, window, SDL_DEFAULT_MOUSE_ID, button, pressed != 0);
        }]=])
        _perlin_uwp_replace(source "SDL_SetMouseFocus(NULL);" "if (!WINRT_UsingRelativeMouseMode) SDL_SetMouseFocus(NULL);")
        _perlin_uwp_replace(source
            "SDL_SendMouseWheel(0, window, SDL_DEFAULT_MOUSE_ID, 0.0f, motion, SDL_MOUSEWHEEL_NORMAL);"
            [=[const bool horizontal = pointerPoint->Properties->IsHorizontalMouseWheel;
    SDL_SendMouseWheel(0, window, SDL_DEFAULT_MOUSE_ID, horizontal ? motion : 0.0f, horizontal ? 0.0f : motion, SDL_MOUSEWHEEL_NORMAL);]=])
        # MouseDelta is relative motion; converting it like an absolute DIP
        # position makes sensitivity depend on TV resolution and window size.
        _perlin_uwp_replace(source [=[const Windows::Foundation::Point mouseDeltaInDIPs((float)args->MouseDelta.X, (float)args->MouseDelta.Y);
    const Windows::Foundation::Point mouseDeltaInSDLWindowCoords = WINRT_TransformCursorPosition(window, mouseDeltaInDIPs, TransformToSDLWindowSize);
    SDL_SendMouseMotion(0, window, SDL_DEFAULT_MOUSE_ID, true, mouseDeltaInSDLWindowCoords.X, mouseDeltaInSDLWindowCoords.Y);]=]
            [=[SDL_SendMouseMotion(0, window, SDL_DEFAULT_MOUSE_ID, true, (float)args->MouseDelta.X, (float)args->MouseDelta.Y);]=])
        _perlin_uwp_replace(source "if (!window || !WINRT_UsingRelativeMouseMode) {
        return;
    }"
            "if (!window || !WINRT_UsingRelativeMouseMode || SDL_GetKeyboardFocus() != window) {
        return;
    }
    if (SDL_GetMouseFocus() != window) SDL_SetMouseFocus(window);")
        _perlin_uwp_replace(source "outputPosition.X = rawPosition.X / nativeWindow->Bounds.Width;\n    outputPosition.Y = rawPosition.Y / nativeWindow->Bounds.Height;"
            "outputPosition.X = rawPosition.X / SDL_max(1.0f, nativeWindow->Bounds.Width);\n    outputPosition.Y = rawPosition.Y / SDL_max(1.0f, nativeWindow->Bounds.Height);")
        file(WRITE "${path}" "// Perlin SDL3 pointer fix v2\n${source}")
    endif()

    set(path "${source_dir}/src/video/winrt/SDL_winrtkeyboard.cpp")
    file(READ "${path}" source)
    string(REPLACE "\r\n" "\n" source "${source}")
    if(NOT source MATCHES "Perlin SDL3 keyboard fix")
        # SDL3 takes a boolean down argument, not the old SDL2 convention.
        _perlin_uwp_replace(source "Uint8 state;" "bool down;")
        _perlin_uwp_replace(source "state = 0;" "down = true;")
        _perlin_uwp_replace(source "state = 1;" "down = false;")
        _perlin_uwp_replace(source "SDL_SendKeyboardKey(0, SDL_DEFAULT_KEYBOARD_ID, rawcode, code, state);"
            "SDL_SendKeyboardKey(0, SDL_DEFAULT_KEYBOARD_ID, rawcode, code, down);")
        file(WRITE "${path}" "// Perlin SDL3 keyboard fix\n${source}")
    endif()

    set(path "${source_dir}/src/video/winrt/SDL_winrtmouse.cpp")
    file(READ "${path}" source)
    string(REPLACE "\r\n" "\n" source "${source}")
    if(NOT source MATCHES "Perlin SDL3 cursor fix")
        _perlin_uwp_replace(source "if (!CoreWindow::GetForCurrentThread()) {\n        return true;\n    }"
            "if (!CoreWindow::GetForCurrentThread()) {\n        return SDL_SetError(\"WinRT cursor requires the CoreWindow thread\");\n    }")
        # A missing transparent cursor must not silently suppress input.
        _perlin_uwp_replace(source "coreWindow->PointerCursor = nullptr;"
            "return SDL_SetError(\"WinRT transparent cursor resource 5000 is unavailable\");")
        _perlin_uwp_replace(source "WINRT_UsingRelativeMouseMode = enabled;"
            "if (!CoreWindow::GetForCurrentThread()) {\n        return SDL_SetError(\"WinRT relative mouse mode requires the CoreWindow thread\");\n    }\n    if (enabled && !WINRT_ShowCursor(NULL)) return false;\n    WINRT_UsingRelativeMouseMode = enabled;")
        file(WRITE "${path}" "// Perlin SDL3 cursor fix\n${source}")
    endif()

    set(path "${source_dir}/src/core/winrt/SDL_winrtapp_direct3d.cpp")
    file(READ "${path}" source)
    string(REPLACE "\r\n" "\n" source "${source}")
    if(NOT source MATCHES "Perlin SDL3 activation fix")
        _perlin_uwp_replace(source [=[SDL_SendKeyboardKey(0, SDL_GLOBAL_KEYBOARD_ID, 0, SDL_SCANCODE_AC_BACK, 0);
    SDL_SendKeyboardKey(0, SDL_GLOBAL_KEYBOARD_ID, 0, SDL_SCANCODE_AC_BACK, 1);]=]
            [=[SDL_SendKeyboardKey(0, SDL_GLOBAL_KEYBOARD_ID, 0, SDL_SCANCODE_AC_BACK, true);
    SDL_SendKeyboardKey(0, SDL_GLOBAL_KEYBOARD_ID, 0, SDL_SCANCODE_AC_BACK, false);]=])
        # Activation must not manufacture an absolute motion event while relative.
        _perlin_uwp_replace(source "SDL_SendMouseMotion(0, window, SDL_GLOBAL_MOUSE_ID, false, cursorPos.X, cursorPos.Y);"
            "if (!(window->flags & SDL_WINDOW_MOUSE_RELATIVE_MODE)) SDL_SendMouseMotion(0, window, SDL_DEFAULT_MOUSE_ID, false, cursorPos.X, cursorPos.Y);")
        # The mouse device can be unavailable on some Xbox/Windows configurations.
        _perlin_uwp_replace(source [=[Windows::Devices::Input::MouseDevice::GetForCurrentView()->MouseMoved +=
        ref new TypedEventHandler<MouseDevice ^, MouseEventArgs ^>(this, &SDL_WinRTApp::OnMouseMoved);]=]
            [=[auto mouseDevice = Windows::Devices::Input::MouseDevice::GetForCurrentView();
    if (mouseDevice != nullptr) {
        mouseDevice->MouseMoved +=
            ref new TypedEventHandler<MouseDevice ^, MouseEventArgs ^>(this, &SDL_WinRTApp::OnMouseMoved);
    }]=])
        file(WRITE "${path}" "// Perlin SDL3 activation fix\n${source}")
    endif()
endfunction()
