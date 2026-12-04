cmake_minimum_required(VERSION 3.20)
include("${PERLIN_SOURCE}/cmake/PerlinUwpPointer.cmake")
set(dir "${TEST_BINARY}/src/video/winrt")
set(core "${TEST_BINARY}/src/core/winrt")
file(MAKE_DIRECTORY "${dir}" "${core}")
# Context fixtures for the pinned release's WinRT input API. This exercises
# the real patch function on unmodified and previously patched dependencies.
file(WRITE "${dir}/SDL_winrtpointerinput.cpp" [=[
    outputPosition.X = rawPosition.X / nativeWindow->Bounds.Width;
    outputPosition.Y = rawPosition.Y / nativeWindow->Bounds.Height;
        Uint8 button, pressed;
        WINRT_GetSDLButtonForPointerPoint(pointerPoint, &button, &pressed);
        SDL_assert(pressed == 1);
        SDL_SendMouseButton(0, window, SDL_DEFAULT_MOUSE_ID, 0, button);
        Uint8 button, pressed;
        WINRT_GetSDLButtonForPointerPoint(pointerPoint, &button, &pressed);
        SDL_assert(pressed == 0);
        SDL_SendMouseButton(0, window, SDL_DEFAULT_MOUSE_ID, 1, button);
    if (!window || WINRT_UsingRelativeMouseMode) { return; }
        Uint8 button, pressed;
        if (WINRT_GetSDLButtonForPointerPoint(pointerPoint, &button, &pressed)) {
            SDL_SendMouseButton(0, window, SDL_DEFAULT_MOUSE_ID, pressed, button);
        }
        SDL_SendMouseMotion(0, window, SDL_DEFAULT_MOUSE_ID, false, windowPoint.X, windowPoint.Y);
        SDL_SetMouseFocus(NULL);
    SDL_SendMouseWheel(0, window, SDL_DEFAULT_MOUSE_ID, 0.0f, motion, SDL_MOUSEWHEEL_NORMAL);
    if (!window || !WINRT_UsingRelativeMouseMode) {
        return;
    }
    const Windows::Foundation::Point mouseDeltaInDIPs((float)args->MouseDelta.X, (float)args->MouseDelta.Y);
    const Windows::Foundation::Point mouseDeltaInSDLWindowCoords = WINRT_TransformCursorPosition(window, mouseDeltaInDIPs, TransformToSDLWindowSize);
    SDL_SendMouseMotion(0, window, SDL_DEFAULT_MOUSE_ID, true, mouseDeltaInSDLWindowCoords.X, mouseDeltaInSDLWindowCoords.Y);
]=])
file(WRITE "${dir}/SDL_winrtkeyboard.cpp" [=[
    Uint8 state;
    switch (args->EventType) {
    case CoreAcceleratorKeyEventType::KeyDown:
        state = 0;
        break;
    case CoreAcceleratorKeyEventType::KeyUp:
        state = 1;
        break;
    }
    SDL_SendKeyboardKey(0, SDL_DEFAULT_KEYBOARD_ID, rawcode, code, state);
]=])
file(WRITE "${dir}/SDL_winrtmouse.cpp" [=[
    if (!CoreWindow::GetForCurrentThread()) {
        return true;
    }
    coreWindow->PointerCursor = nullptr;
    WINRT_UsingRelativeMouseMode = enabled;
]=])
file(WRITE "${core}/SDL_winrtapp_direct3d.cpp" [=[
    SDL_SendKeyboardKey(0, SDL_GLOBAL_KEYBOARD_ID, 0, SDL_SCANCODE_AC_BACK, 0);
    SDL_SendKeyboardKey(0, SDL_GLOBAL_KEYBOARD_ID, 0, SDL_SCANCODE_AC_BACK, 1);
    SDL_SendMouseMotion(0, window, SDL_GLOBAL_MOUSE_ID, false, cursorPos.X, cursorPos.Y);
    Windows::Devices::Input::MouseDevice::GetForCurrentView()->MouseMoved +=
        ref new TypedEventHandler<MouseDevice ^, MouseEventArgs ^>(this, &SDL_WinRTApp::OnMouseMoved);
]=])
set(paths "${dir}/SDL_winrtpointerinput.cpp" "${dir}/SDL_winrtkeyboard.cpp" "${dir}/SDL_winrtmouse.cpp" "${core}/SDL_winrtapp_direct3d.cpp")
# Save untouched fixtures and apply to clean sources.
foreach(p IN LISTS paths)
    file(READ "${p}" source)
    file(WRITE "${p}.original" "${source}")
endforeach()
perlin_patch_uwp_pointer_input("${TEST_BINARY}")
foreach(p IN LISTS paths)
    file(READ "${p}" once)
    file(WRITE "${p}.patched" "${once}")
endforeach()
perlin_patch_uwp_pointer_input("${TEST_BINARY}")
foreach(p IN LISTS paths)
    file(READ "${p}" twice)
    file(READ "${p}.patched" once)
    if(NOT once STREQUAL twice)
        message(FATAL_ERROR "UWP patch is not idempotent: ${p}")
    endif()
endforeach()
file(READ "${dir}/SDL_winrtpointerinput.cpp" pointer)
file(READ "${dir}/SDL_winrtkeyboard.cpp" keyboard)
file(READ "${dir}/SDL_winrtmouse.cpp" mouse)
file(READ "${core}/SDL_winrtapp_direct3d.cpp" app)
string(REGEX MATCHALL "button, pressed != 0" calls "${pointer}")
list(LENGTH calls count)
if(NOT count EQUAL 3 OR pointer MATCHES "SDL_assert\\(pressed" OR pointer MATCHES "if \\(!window \\|\\| WINRT_UsingRelativeMouseMode" OR pointer MATCHES "mouseDeltaInSDLWindowCoords" OR NOT pointer MATCHES "IsHorizontalMouseWheel" OR NOT pointer MATCHES "SDL_GetKeyboardFocus" OR NOT keyboard MATCHES "down = true" OR NOT keyboard MATCHES "down = false" OR NOT mouse MATCHES "transparent cursor resource" OR NOT mouse MATCHES "CoreWindow thread" OR NOT app MATCHES "SDL_WINDOW_MOUSE_RELATIVE_MODE" OR NOT app MATCHES "SDL_SCANCODE_AC_BACK, true" OR NOT app MATCHES "mouseDevice != nullptr")
    message(FATAL_ERROR "UWP input fixes not applied")
endif()
# Verify compatibility with CPM caches containing Perlin's previous pointer patch.
file(READ "${dir}/SDL_winrtpointerinput.cpp.original" old)
string(REGEX REPLACE "SDL_assert\\(pressed == [01]\\);" "" old "${old}")
foreach(arg IN ITEMS 0 1 pressed)
    string(REPLACE "SDL_SendMouseButton(0, window, SDL_DEFAULT_MOUSE_ID, ${arg}, button);" "if (button) SDL_SendMouseButton(0, window, SDL_DEFAULT_MOUSE_ID, button, pressed != 0);" old "${old}")
endforeach()
string(REPLACE "if (!window || WINRT_UsingRelativeMouseMode)" "if (!window)" old "${old}")
string(REPLACE "SDL_SendMouseMotion(0, window, SDL_DEFAULT_MOUSE_ID, false, windowPoint.X, windowPoint.Y);" "if (!WINRT_UsingRelativeMouseMode) SDL_SendMouseMotion(0, window, SDL_DEFAULT_MOUSE_ID, false, windowPoint.X, windowPoint.Y);" old "${old}")
string(REPLACE "Uint8 button, pressed;" "Uint8 button = 0, pressed = 0;" old "${old}")
file(WRITE "${dir}/SDL_winrtpointerinput.cpp" "// Perlin SDL3 pointer fix\n${old}")
perlin_patch_uwp_pointer_input("${TEST_BINARY}")
file(READ "${dir}/SDL_winrtpointerinput.cpp" upgraded)
string(REPLACE "// Perlin SDL3 pointer fix\n" "" upgraded "${upgraded}")
if(NOT upgraded STREQUAL pointer)
    message(FATAL_ERROR "Old SDL dependency cache was not upgraded correctly")
endif()
message(STATUS "Four-file UWP source transformation, repeat application, old cache upgrade: passed")
