#include "util/AndroidPerformance.hpp"
#include "util/BuildTitle.hpp"
#include <algorithm>
#include "client/platform/sdl/AppPlatform_SDL.hpp"
#include "client/platform/sdl/DesktopEntry.hpp"
#include "client/platform/sdl/CursorCapturePolicy.hpp"
#ifdef PERLIN_UWP
#include "client/platform/sdl/UwpInputPolicy.hpp"
#endif
#include "client/systems/renderer/gpu/RenderContext_rhi.hpp"
#include "client/systems/renderer/gpu/GpuCore.hpp"
#include "client/systems/renderer/gpu/SafeMode.hpp"
#include "client/systems/input/Input.hpp"
#include "client/systems/bindings/Keys.hpp"
#include "client/systems/bindings/KeyMapping.hpp"

#include <SDL3/SDL.h>
#if defined(__ANDROID__)
#include <jni.h>
#include <android/native_window.h>
#endif

#ifdef _WIN32
#include <windows.h>
#ifdef PERLIN_UWP
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Display.h>
#include <winrt/Windows.System.Profile.h>
#include <winrt/Windows.UI.Core.h>
#endif
#endif

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include "util/Env.hpp"
#include "util/GamePerformance.hpp"
#include <filesystem>
#include "util/Paths.hpp"
#include "util/Resources.hpp"
#include "util/ResourcePaths.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include <fstream>
#include <iterator>
#include <cstdlib>
#include <memory>
#include <iostream>
#include <thread>
#include "util/Log.hpp"
#ifdef PERLIN_MOBILE
#include "client/platform/sdl/MobileImport.hpp"
#endif
#include "util/FileIo.hpp"
#ifdef PERLIN_IOS
#include "client/platform/ios/DocumentPicker.hpp"
#endif

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/html5.h>
#include <miniz.h>
#endif

namespace {
    void ApplyWindowIcon(SDL_Window* window) {
#if !defined(PERLIN_MOBILE) && !defined(__EMSCRIPTEN__)
        std::string png;
        perlin::Texture icon;
        if (!window || !perlin::resources::Read(perlin::resources::path::kAppIcon, png) ||
            !perlin::LoadTextureMemory(reinterpret_cast<const unsigned char*>(png.data()), png.size(),
                                       icon) ||
            icon.width <= 0 || icon.height <= 0)
            return;
        if (SDL_Surface* surface = SDL_CreateSurfaceFrom(icon.width, icon.height, SDL_PIXELFORMAT_RGBA32,
                                                         icon.pixels.data(), icon.width * 4)) {
            SDL_SetWindowIcon(window, surface);
            SDL_DestroySurface(surface);
        }
#else
        (void)window;
#endif
    }

}

#ifdef __EMSCRIPTEN__

// clang-format off
EM_JS(void, perlin_js_viewport, (int* result), {
    var dimensions;
    if (Module['perlinCanvasViewport']) dimensions = Module['perlinCanvasViewport']();
    else {
        var rect = Module.canvas.getBoundingClientRect(), dpr = window.devicePixelRatio || 1;
        dimensions = [Math.round(rect.width), Math.round(rect.height), Math.round(rect.width*dpr), Math.round(rect.height*dpr)];
    }
    var i = result >> 2;
    for (var n = 0; n < 4; ++n) HEAP32[i+n] = Math.max(0, dimensions[n]);
});
// clang-format on

#endif
std::unique_ptr<perlin::RenderContext> AppPlatform_SDL::CreateRenderContext() {
    return std::make_unique<perlin::RenderContext_rhi>();
}

#ifdef SDL_PLATFORM_ANDROID
void AppPlatform_SDL::RetainAndroidWindow(void* handle) {
    std::lock_guard lock(androidWindowMutex);
    if (androidWindow.get() == handle)
        return;
    if (handle)
        ANativeWindow_acquire(static_cast<ANativeWindow*>(handle));
    androidWindow = std::shared_ptr<void>(handle, [](void* p) {
        if (p)
            ANativeWindow_release(static_cast<ANativeWindow*>(p));
    });
}
#endif

perlin::NativeWindowInfo AppPlatform_SDL::GetNativeWindowInfo() {
#ifdef SDL_PLATFORM_ANDROID
    std::lock_guard lock(androidWindowMutex);
    if (!androidSurface.Ready())
        return {};
    return {androidWindow.get(), native.display, native.wayland, androidWindow};
#else
    return native;
#endif
}

bool AppPlatform_SDL::TakeSurfaceChanged() {
#ifdef SDL_PLATFORM_ANDROID
    const bool replaced = androidSurface.TakeChanged();
    return surfaceChanged.exchange(false) || replaced;
#else
    return surfaceChanged.exchange(false);
#endif
}

void AppPlatform_SDL::GetFramebufferSize(int& width, int& height) {
    const auto pixels = FramebufferExtent();
    width = pixels.width;
    height = pixels.height;
#if defined(SDL_PLATFORM_WIN32) && !defined(PERLIN_UWP)
    // SDL's last resize event can precede the native render child's resize. Use the extent
    // of the HWND the swapchain actually presents to (not the outer window bounds).
    if (native.window && !WindowMinimized()) {
        RECT rect{};
        if (GetClientRect(static_cast<HWND>(native.window), &rect) && rect.right > 0 && rect.bottom > 0) {
            width = rect.right;
            height = rect.bottom;
        }
    }
#endif
}

void AppPlatform_SDL::SetTitle(const std::string& title) {
    if (args.headless) return;
    std::lock_guard lock(titleMutex);
    pendingTitle = title;
    titleDirty = true;
}

bool AppPlatform_SDL::WindowFocused() const {
#ifdef PERLIN_UWP
    return !backgrounded.load() && uwpFocused.load();
#elif defined(PERLIN_MOBILE)
    return mobileFocused.load() && !WindowMinimized();
#else
    return window && (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS) != 0;
#endif
}

bool AppPlatform_SDL::WindowMinimized() const {
#ifdef PERLIN_UWP
    return backgrounded.load() || uwpMinimized.load();
#elif defined(SDL_PLATFORM_ANDROID)
    return !args.headless && (!androidSurface.Ready() || !FramebufferExtent().Valid());
#elif defined(PERLIN_IOS)
    return !args.headless && (backgrounded.load() || mobileMinimized.load() || !FramebufferExtent().Valid());
#else
    return window && (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) != 0;
#endif
}

double AppPlatform_SDL::DisplayRefreshHz() {
    if (args.headless) return 0;
#ifdef PERLIN_UWP
    return uwpRefreshHz.load(std::memory_order_relaxed);
#else
    static double cached = 0.0;
    static auto checked = std::chrono::steady_clock::time_point{};
    const auto now = std::chrono::steady_clock::now();
    if (now - checked < std::chrono::seconds(2))
        return cached;
    checked = now;
    struct Query {
        SDL_Window* window;
        double hz;
    } query{window, 0.0};
    SDL_RunOnMainThread(
        [](void* data) {
            auto* q = static_cast<Query*>(data);
            const SDL_DisplayID display =
                q->window ? SDL_GetDisplayForWindow(q->window) : SDL_GetPrimaryDisplay();
            if (const SDL_DisplayMode* mode = display ? SDL_GetCurrentDisplayMode(display) : nullptr)
                q->hz = static_cast<double>(mode->refresh_rate);
        },
        &query, true);
    cached = query.hz;
    return cached;
#endif
}

bool AppPlatform_SDL::Initialize() {
    if (args.headless) {
        // No SDL video subsystem, native window or display server.
        if (!SDL_Init(SDL_INIT_EVENTS)) {
            perlin::Log("sdl", "headless SDL_Init failed: {}", SDL_GetError());
            return false;
        }
        perlin::Log("sdl", "headless: no native window; using an offscreen render target");
        native = {};
        game = createApplication(args);
        if (!game || !game->Initialize(this)) return false;
        if (args.controlPort) SetCursorCaptured(true);
        return true;
    }
#ifdef __EMSCRIPTEN__
    SDL_SetHint(SDL_HINT_EMSCRIPTEN_ASYNCIFY, "0");
    perlin::Log("web", "engine presentation bridge v3");
#endif
#ifdef PERLIN_MOBILE
    touchMode = true;
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
#endif
#ifdef SDL_PLATFORM_ANDROID
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
    // Native device-code polling and main-thread callbacks must keep running
    // when the system browser backgrounds the SDL activity.
    SDL_SetHint(SDL_HINT_ANDROID_BLOCK_ON_PAUSE, "0");
#endif
#ifdef PERLIN_IOS
    SDL_SetHint(SDL_HINT_IOS_HIDE_HOME_INDICATOR, "2");
#endif
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
#ifdef PERLIN_UWP
    // Use the same unscaled relative motion convention as desktop mouselook.
    SDL_SetHint(SDL_HINT_MOUSE_RELATIVE_SYSTEM_SCALE, "0");
    // The Xbox fork already consumes system BackRequested, while we
    // receive controller B via SDL_GAMEPAD_BUTTON events.
    SDL_SetHint(SDL_HINT_WINRT_HANDLE_BACK_BUTTON, "1");
    SDL_SetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD, "auto");
#endif
    if (const char* t = std::getenv("PERLIN_TOUCH"))
        touchMode = touchMode || std::atoi(t) != 0;
    SDL_SetAppMetadata("Perlin", nullptr, "io.perlin.client");
    SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_TYPE_STRING, "game");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_GAMEPAD)) {
        perlin::Log("sdl", "SDL_Init failed: {}", SDL_GetError());
        return false;
    }
#ifdef PERLIN_MOBILE
    virtualPointer = true;
#endif
#ifdef __EMSCRIPTEN__

    virtualPointer = true;
#endif
#ifdef SDL_PLATFORM_ANDROID

    tvMode = SDL_IsTV();
    if (tvMode || SDL_IsChromebook() || SDL_IsDeXMode()) {
        touchMode = false;
        perlin::Log("sdl", "{}: mouse, keyboard and controller first",
                    tvMode ? "TV" : "desktop-class Android");
    }
#endif

#ifdef PERLIN_UWP
    virtualPointer = true;
    tvMode = true;
    touchMode = false;
#endif
    SDL_PropertiesID props = SDL_CreateProperties();
    const std::string windowTitle = perlin::build::WindowTitle(PERLIN_VERSION, PERLIN_BUILD_CHANNEL, PERLIN_TITLE_COMMIT);
    SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_TITLE_STRING, windowTitle.c_str());
    int startW = 1280, startH = 720;
    if (const char* size = PERLIN_ENV("PERLIN_WINDOW_SIZE"))
        if (std::sscanf(size, "%dx%d", &startW, &startH) != 2 || startW < 64 || startH < 64)
            startW = 1280, startH = 720;
#ifdef __EMSCRIPTEN__
    // The HTML shell owns the CSS extent. Do not enter SDL fill-document
    // mode, which reparents overlays and takes control of backing size.
    int initialViewport[4]{};
    perlin_js_viewport(initialViewport);
    if (initialViewport[0] > 0 && initialViewport[1] > 0) {
        startW = initialViewport[0];
        startH = initialViewport[1];
    }
#endif
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, startW);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, startH);
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_RESIZABLE_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_HIDDEN_BOOLEAN, args.hidden);
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_HIGH_PIXEL_DENSITY_BOOLEAN, true);
#if defined(PERLIN_MOBILE) || defined(PERLIN_UWP)
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_FULLSCREEN_BOOLEAN, true);
#endif
#ifdef SDL_PLATFORM_APPLE
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_METAL_BOOLEAN, true);
#endif
    window = SDL_CreateWindowWithProperties(props);
    SDL_DestroyProperties(props);
    if (!window) {
        perlin::Log("sdl", "window creation failed: {}", SDL_GetError());
        return false;
    }
    ApplyWindowIcon(window);
    {
        std::ifstream marker(perlin::paths::DataDir() + "/gpu-hang.txt");
        perlin::gpu::CrashDiagnostics() = marker.good() || SDL_getenv("PERLIN_GPU_DIAG") != nullptr;
    }
    perlin::gpu::GpuLostHandler() = [] {
        const std::string path = perlin::paths::DataDir() + "/gpu-hang.txt";
        int count = 0;
        {
            std::ifstream in(path);
            in >> count;
        }
        std::ofstream(path, std::ios::trunc) << (count + 1);
        SDL_ShowSimpleMessageBox(
            SDL_MESSAGEBOX_ERROR, "Perlin",
            "The graphics driver stopped responding and reset the GPU.\nPerlin will close. The next launch uses "
            "safer rendering settings automatically.",
            nullptr);
    };
#if defined(SDL_PLATFORM_WIN32) && !defined(PERLIN_UWP)
    if (HWND hwnd = static_cast<HWND>(
            SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr))) {
        using SetAttribute = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
        if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll")) {
            if (auto set = reinterpret_cast<SetAttribute>(reinterpret_cast<void*>(GetProcAddress(dwm, "DwmSetWindowAttribute")))) {
                const BOOL dark = TRUE;
                if (FAILED(set(hwnd, 20, &dark, sizeof dark)))
                    set(hwnd, 19, &dark, sizeof dark);
                const COLORREF caption = RGB(24, 24, 27);
                set(hwnd, 35, &caption, sizeof caption);
            }
        }
        if (HDC dc = GetDC(hwnd)) {
            RECT r{};
            GetClientRect(hwnd, &r);
            HBRUSH brush = CreateSolidBrush(RGB(19, 20, 22));
            FillRect(dc, &r, brush);
            DeleteObject(brush);
            ReleaseDC(hwnd, dc);
        }
    }
#endif
    perlin::platform::RegisterDesktopEntry();

    SDL_PropertiesID wp = SDL_GetWindowProperties(window);
    const char* driver = SDL_GetCurrentVideoDriver();
    std::string drv = driver ? driver : "";
#if defined(SDL_PLATFORM_EMSCRIPTEN)
    native.window = const_cast<char*>("#canvas");
#elif defined(PERLIN_UWP)
    native.window = SDL_GetPointerProperty(wp, SDL_PROP_WINDOW_WINRT_WINDOW_POINTER, nullptr);
#elif defined(SDL_PLATFORM_WIN32)
    native.window = SDL_GetPointerProperty(wp, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
#elif defined(SDL_PLATFORM_APPLE)

    metalView = SDL_Metal_CreateView(window);
    native.window = metalView ? SDL_Metal_GetLayer(static_cast<SDL_MetalView>(metalView)) : nullptr;
#elif defined(SDL_PLATFORM_ANDROID)
    // The render thread waits for the event pump to publish the first drawable.
    androidSurface.Initialize(nullptr);
#else
    if (drv == "wayland") {
        native.wayland = true;
        native.display = SDL_GetPointerProperty(wp, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
        native.window = SDL_GetPointerProperty(wp, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
    } else {
        native.display = SDL_GetPointerProperty(wp, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
        native.window = reinterpret_cast<void*>(
            (uintptr_t)SDL_GetNumberProperty(wp, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
    }
#endif
#ifndef SDL_PLATFORM_ANDROID
    if (!native.window) {
        perlin::Log("sdl", "no native window handle for video driver '{}'", drv);
        return false;
    }
#endif
    perlin::Log("sdl", "video driver: {}", drv);
#ifdef PERLIN_MOBILE
    framebuffer = 0;
#endif

#ifdef PERLIN_UWP
    DetectUwpDisplay();
    if (!args.hidden && !SDL_ShowWindow(window))
        perlin::Log("uwp", "SDL_ShowWindow failed: {}", SDL_GetError());
    SDL_PumpEvents();
    SyncUwpWindowState();
    SyncUwpRefresh();
    SyncWindowMetrics(true);
    const auto pixels = FramebufferExtent();
    perlin::Log("uwp", "window ready: {}x{} flags={} native={}",
                pixels.width, pixels.height,
                static_cast<uint64_t>(SDL_GetWindowFlags(window)), native.window);
#else
    SyncWindowMetrics(true);
#if !defined(PERLIN_MOBILE) && !defined(__EMSCRIPTEN__)
    SyncDesktopFullscreen();
#endif
#endif
    game = createApplication(args);
    if (!game->Initialize(this))
        return false;
    if (touchMode)
        game->GetInput().SetCaptured(true);
    if (args.hidden && args.controlPort)
        SetCursorCaptured(true);
#ifndef __EMSCRIPTEN__
    if (!args.hidden)
        SDL_RaiseWindow(window);
#ifdef PERLIN_UWP
    if (!args.hidden)
        SyncUwpCursor();
#endif
#endif
    return true;
}

void AppPlatform_SDL::SetFullscreen(bool fullscreen, perlin::display::FullscreenMode mode) {
#if defined(PERLIN_UWP)
    (void)mode;
    uwpFullscreenRequest.store(fullscreen ? 1 : 0, std::memory_order_release);
    if (SDL_IsMainThread()) SyncUwpFullscreen();
#elif defined(PERLIN_MOBILE) || defined(__EMSCRIPTEN__)
    (void)fullscreen;
    (void)mode;
#else
    if (!window || args.hidden || args.headless) return;
    std::lock_guard lock(fullscreenMutex);
    fullscreenRequest = {fullscreen, perlin::display::Normalize(mode)};
    fullscreenPending = true;
#endif
}

bool AppPlatform_SDL::IsFullscreen() const {
#ifdef PERLIN_UWP
    return uwpFullscreen.load(std::memory_order_acquire);
#elif defined(PERLIN_MOBILE) || defined(__EMSCRIPTEN__)
    return false;
#else
    return desktopFullscreen.load(std::memory_order_acquire);
#endif
}

perlin::display::FullscreenModes AppPlatform_SDL::GetFullscreenModes() const {
#if !defined(PERLIN_UWP) && !defined(PERLIN_MOBILE) && !defined(__EMSCRIPTEN__)
    std::lock_guard lock(fullscreenMutex);
    return fullscreenModes;
#else
    return {};
#endif
}

#if !defined(PERLIN_UWP) && !defined(PERLIN_MOBILE) && !defined(__EMSCRIPTEN__)
namespace {
    perlin::display::FullscreenMode DisplayModeKey(const SDL_DisplayMode& mode) {
        const double hz = mode.refresh_rate_numerator > 0 && mode.refresh_rate_denominator > 0
                              ? static_cast<double>(mode.refresh_rate_numerator) / mode.refresh_rate_denominator
                              : mode.refresh_rate;
        return perlin::display::FromDisplayMode(mode.w, mode.h, mode.pixel_density, hz);
    }
}

void AppPlatform_SDL::SyncDesktopFullscreen() {
    if (!window || args.hidden || args.headless || !SDL_IsMainThread()) return;
    desktopFullscreen.store((SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0,
                            std::memory_order_release);
    const SDL_DisplayID display = SDL_GetDisplayForWindow(window);
    const char* driver = SDL_GetCurrentVideoDriver();
    const bool canSelectMode = driver && perlin::display::CanSelectNativeMode(driver);
    const bool displayChanged = display != fullscreenDisplay;
    FullscreenRequest request;
    bool pending;
    {
        std::lock_guard lock(fullscreenMutex);
        pending = fullscreenPending;
        request = fullscreenRequest;
        fullscreenPending = false;
    }
    if (displayChanged || fullscreenModesDirty) {
        fullscreenDisplay = display;
        fullscreenModesDirty = false;
        perlin::display::FullscreenModes next;
        if (display) {
            if (const SDL_DisplayMode* desktop = SDL_GetDesktopDisplayMode(display))
                next.desktop = DisplayModeKey(*desktop);
            if (canSelectMode) {
                int count = 0;
                SDL_DisplayMode** available = SDL_GetFullscreenDisplayModes(display, &count);
                for (int i = 0; available && i < count; ++i)
                    if (available[i]) next.modes.push_back(DisplayModeKey(*available[i]));
                SDL_free(available);
            }
        }
        next.Canonicalize();
        std::lock_guard lock(fullscreenMutex);
        fullscreenModes = std::move(next);
    }
    // Re-resolve the saved mode if a fullscreen window moves to another display.
    if (!pending && !(displayChanged && desktopFullscreen.load() && request.fullscreen)) return;
    if (!request.fullscreen) {
        if (desktopFullscreen.load() && !SDL_SetWindowFullscreen(window, false))
            perlin::Log("sdl", "leave fullscreen failed: {}", SDL_GetError());
    } else {
        const SDL_DisplayMode* chosen = nullptr;
        SDL_DisplayMode** available = nullptr;
        if (display && canSelectMode && request.mode.Valid()) {
            int count = 0;
            available = SDL_GetFullscreenDisplayModes(display, &count);
            for (int i = 0; available && i < count; ++i) {
                if (available[i] && DisplayModeKey(*available[i]) == request.mode) {
                    chosen = available[i];
                    break;
                }
            }
            if (!chosen)
                perlin::Log("sdl", "saved fullscreen resolution unavailable; using desktop mode");
        }
        const SDL_DisplayMode* current = SDL_GetWindowFullscreenMode(window);
        const bool changeMode = (chosen == nullptr) != (current == nullptr) ||
                                (chosen && current && DisplayModeKey(*chosen) != DisplayModeKey(*current));
        if (changeMode && !SDL_SetWindowFullscreenMode(window, chosen)) {
            perlin::Log("sdl", "fullscreen mode selection failed: {}; using desktop mode", SDL_GetError());
            if (!SDL_SetWindowFullscreenMode(window, nullptr)) {
                perlin::Log("sdl", "desktop fullscreen fallback failed: {}", SDL_GetError());
                SDL_free(available);
                return;
            }
        }
        SDL_free(available);
        if (!desktopFullscreen.load() && !SDL_SetWindowFullscreen(window, true))
            perlin::Log("sdl", "enter fullscreen failed: {}", SDL_GetError());
    }
    // SDL may apply the requested mode asynchronously. Normal resize events update
    // framebuffer dimensions and let the renderer rebuild the swapchain safely.
    desktopFullscreen.store((SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0,
                            std::memory_order_release);
    SyncWindowMetrics(true);
}
#endif

void AppPlatform_SDL::SetCursorCaptured(bool captured) {
    if (args.hidden) {
        const bool want = captured && args.controlPort != 0;
        if (game)
            game->GetInput().SetCaptured(want);
        return;
    }
#ifdef PERLIN_UWP
    // Screens and mods request capture on the render thread. CoreWindow and
    // SDL video calls must run on the window-owning thread, without blocking
    // rendering or reporting success before native capture is applied.
    uwpCaptureRequested.store(captured, std::memory_order_release);
    if (SDL_IsMainThread())
        SyncUwpCursor();
#else
    cursorRequested.store(captured, std::memory_order_release);
    if (SDL_IsMainThread())
        ApplyNativeCursorRequest();
#endif
}

#ifndef PERLIN_UWP
void AppPlatform_SDL::ApplyNativeCursorRequest() {
    if (!window || !game || args.hidden || !SDL_IsMainThread())
        return;
    auto& input = game->GetInput();
    const bool want = perlin::platform::WantsNativeCapture(
        cursorRequested.load(std::memory_order_acquire), WindowFocused(), WindowMinimized(),
        input.TextMode(), touchMode, input.FreeCursor(), input.FocusPausePending());
    if (want != SDL_GetWindowRelativeMouseMode(window))
        SDL_SetWindowRelativeMouseMode(window, want);
    SyncNativeCursorCapture();
}

void AppPlatform_SDL::SyncNativeCursorCapture() {
    if (!window || args.hidden) return;
    const bool nativeCaptured = SDL_GetWindowRelativeMouseMode(window);
    if (cursorCaptured != nativeCaptured) {
        cursorCaptured = nativeCaptured;
        if (game) {
            float dx, dy;
            game->GetInput().TakeMouseDelta(dx, dy);
        }
    }
    if (game) game->GetInput().SetCaptured(touchMode || cursorCaptured);
}
#endif

#ifdef PERLIN_UWP
void AppPlatform_SDL::SyncUwpRefresh() {
    const auto now = std::chrono::steady_clock::now();
    if (!window || !SDL_IsMainThread() || now - uwpRefreshChecked < std::chrono::seconds(2)) return;
    uwpRefreshChecked = now;
    const auto display = SDL_GetDisplayForWindow(window);
    if (const SDL_DisplayMode* mode = display ? SDL_GetCurrentDisplayMode(display) : nullptr) {
        double hz = mode->refresh_rate;
        if (hz <= 0 && mode->refresh_rate_denominator > 0)
            hz = static_cast<double>(mode->refresh_rate_numerator) / mode->refresh_rate_denominator;
        if (hz > 0) uwpRefreshHz = hz;
    }
}

void AppPlatform_SDL::SyncUwpWindowState() {
    if (!window || !SDL_IsMainThread()) return;
    const auto flags = SDL_GetWindowFlags(window);
    uwpFocused = (flags & SDL_WINDOW_INPUT_FOCUS) != 0 && SDL_GetKeyboardFocus() == window;
    uwpMinimized = (flags & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) != 0;
    uwpFullscreen = (flags & SDL_WINDOW_FULLSCREEN) != 0;
}

void AppPlatform_SDL::SyncUwpFullscreen() {
    if (!window || args.hidden || !SDL_IsMainThread() || !WindowFocused() || WindowMinimized()) return;
    const int request = uwpFullscreenRequest.exchange(-1, std::memory_order_acq_rel);
    if (request < 0 || (request != 0) == uwpFullscreen.load()) return;
    if (!SDL_SetWindowFullscreen(window, request != 0))
        perlin::Log("uwp", "fullscreen request {} failed: {}", request, SDL_GetError());
    SyncUwpWindowState();
}

void AppPlatform_SDL::SyncUwpCursor() {
    if (!window || !game || args.hidden || !SDL_IsMainThread())
        return;
    SyncUwpWindowState();
    auto& input = game->GetInput();
    const bool active = WindowFocused() && !WindowMinimized();
    const bool want = perlin::uwp::WantsRelative(uwpCaptureRequested.load(std::memory_order_acquire),
                                                active, input.TextMode() || input.FreeCursor() || input.FocusPausePending(), touchMode);
    if (want != uwpPreviousWant) {
        uwpPreviousWant = want;
        uwpCaptureRetry = {};
    }
    const bool relative = SDL_GetWindowRelativeMouseMode(window);
    const auto now = std::chrono::steady_clock::now();
    if (want != relative && now >= uwpCaptureRetry) {
        float dx, dy;
        input.TakeMouseDelta(dx, dy);
        if (!SDL_SetWindowRelativeMouseMode(window, want)) {
            perlin::Log("uwp", "relative mouse mode {} failed: {}", want, SDL_GetError());
            uwpCaptureRetry = now + std::chrono::milliseconds(250);
        } else {
            uwpCaptureRetry = {};
            uwpRelativeChangeTimestamp = SDL_GetTicksNS();
            perlin::Log("uwp", "relative mouse mode {}", want ? "enabled" : "disabled");
        }
    }
    const bool wasCaptured = cursorCaptured;
    cursorCaptured = want && SDL_GetWindowRelativeMouseMode(window);
    // Gamepads do not need a system mouse capture. A physical mouse must
    // never be treated as captured if SDL refused the request.
    input.SetCaptured(perlin::uwp::LogicalCaptured(want, cursorCaptured,
        input.ActiveDevice() == perlin::InputDevice::Gamepad, touchMode, active));
    if (wasCaptured != cursorCaptured) {
        float dx, dy;
        input.TakeMouseDelta(dx, dy);
        if (!cursorCaptured) {
            float x, y;
            SDL_GetMouseState(&x, &y);
            SyncPointer(x, y, input);
        }
    }
    if (cursorCaptured) {
        pointerShown = false;
        if (SDL_CursorVisible()) SDL_HideCursor();
    } else if (!want && active) {
        // The controller draws its own pointer; a hardware mouse uses the
        // native one. Do not ask WinRT to warp a physical cursor.
        const bool controllerPointer = pointerShown && input.ActiveDevice() == perlin::InputDevice::Gamepad;
        if (controllerPointer && SDL_CursorVisible())
            SDL_HideCursor();
        else if (!controllerPointer && !SDL_CursorVisible())
            SDL_ShowCursor();
    }
}

void AppPlatform_SDL::DetectUwpDisplay() {
    // Preserve the Xbox SDL fork's negotiated HDMI extent and console limits.
    try {
        uwpDesktop = winrt::Windows::System::Profile::AnalyticsInfo::VersionInfo().DeviceFamily() == L"Windows.Desktop";
    } catch (const winrt::hresult_error&) {
        uwpDesktop = false;
    }
}

perlin::display::Extent AppPlatform_SDL::UwpDesktopPixels() const {
    if (!uwpDesktop) return {};
    try {
        const auto core = winrt::Windows::UI::Core::CoreWindow::GetForCurrentThread();
        if (core) {
            const auto bounds = core.Bounds();
            const auto display = winrt::Windows::Graphics::Display::DisplayInformation::GetForCurrentView();
            return perlin::display::PixelsFromDips(bounds.Width, bounds.Height, display.LogicalDpi());
        }
    } catch (const winrt::hresult_error&) {
        // CoreWindow can be temporarily unavailable when suspended.
    }
    return {};
}
#endif

void AppPlatform_SDL::SyncWindowMetrics(bool force) {
    if (!window || !SDL_IsMainThread()) return;
    const auto now = std::chrono::steady_clock::now();
    // Window events handle normal resizing immediately; poll for DPI-only
    // changes, delayed native surface resizes and mobile resume as a fallback.
#ifndef __EMSCRIPTEN__
    if (!force && now - metricsChecked < std::chrono::milliseconds(100)) return;
#endif
    metricsChecked = now;
    perlin::display::Metrics next;
    if (!SDL_GetWindowSize(window, &next.logical.width, &next.logical.height) ||
        !SDL_GetWindowSizeInPixels(window, &next.pixels.width, &next.pixels.height)) {
#ifdef PERLIN_MOBILE
        framebuffer = 0;
#endif
        return;
    }
#ifdef __EMSCRIPTEN__
    int viewport[4]{};
    perlin_js_viewport(viewport);
    if (viewport[0] <= 0 || viewport[1] <= 0 || viewport[2] <= 0 || viewport[3] <= 0) return;
    // SDL logical size is needed for input. The canvas backing size, not
    // SDL's possibly stale pixel-size event, is the authority for rendering.
    if (next.logical.width != viewport[0] || next.logical.height != viewport[1])
        SDL_SetWindowSize(window, viewport[0], viewport[1]);
    int canvasW = 0, canvasH = 0;
    if (emscripten_get_canvas_element_size("#canvas", &canvasW, &canvasH) != EMSCRIPTEN_RESULT_SUCCESS) return;
    if (canvasW != viewport[2] || canvasH != viewport[3]) {
        // Even an equal-size canvas assignment clears its contents. Only
        // resize when needed, before the renderer acquires the next image.
        if (emscripten_set_canvas_element_size("#canvas", viewport[2], viewport[3]) != EMSCRIPTEN_RESULT_SUCCESS ||
            emscripten_get_canvas_element_size("#canvas", &canvasW, &canvasH) != EMSCRIPTEN_RESULT_SUCCESS) return;
    }
    if (canvasW <= 0 || canvasH <= 0) return;
    next.logical = {viewport[0], viewport[1]};
    next.pixels = {canvasW, canvasH};
    next.contentScale = float(canvasH) / float(viewport[1]);
#else
    next.contentScale = SDL_GetWindowDisplayScale(window);
#endif
    if (!std::isfinite(next.contentScale) || next.contentScale <= 0.0f)
        next.contentScale = 1.0f;
#ifdef PERLIN_UWP
    if (const auto physical = UwpDesktopPixels(); physical.Valid())
        next.pixels = physical;
#elif defined(SDL_PLATFORM_WIN32)
    ResizeRenderSurface();
    RECT rect{};
    if (native.window && !WindowMinimized() && GetClientRect(static_cast<HWND>(native.window), &rect) &&
        rect.right > 0 && rect.bottom > 0)
        next.pixels = {static_cast<int>(rect.right), static_cast<int>(rect.bottom)};
#endif
    if (!next.Valid()) {
#ifdef PERLIN_MOBILE
        framebuffer = 0;
        if (game)
            touch.Cancel(game->GetInput());
#endif
        return;
    }
#ifdef PERLIN_MOBILE
    SDL_Rect safe{};
    if (SDL_GetWindowSafeArea(window, &safe) && safe.w > 0 && safe.h > 0 && safe.x >= 0 && safe.y >= 0 &&
        safe.x + safe.w <= next.logical.width && safe.y + safe.h <= next.logical.height) {
        touch.SetSafeInsets(next.X(safe.x), next.Y(safe.y), next.X(next.logical.width - safe.x - safe.w),
                            next.Y(next.logical.height - safe.y - safe.h));
    }
#endif
    const auto old = windowMetrics;
    if (next == old && game && FramebufferExtent().Valid())
        return;
    windowMetrics = next;
    framebuffer.store(perlin::display::Pack(next.pixels), std::memory_order_release);
    if (next.pixels != old.pixels && pointerShown) {
        pointerX = std::clamp(perlin::display::PixelCoordinate(pointerX.load(), old.pixels.width, next.pixels.width),
                              0.0f, static_cast<float>(next.pixels.width - 1));
        pointerY = std::clamp(perlin::display::PixelCoordinate(pointerY.load(), old.pixels.height, next.pixels.height),
                              0.0f, static_cast<float>(next.pixels.height - 1));
        if (game) game->GetInput().OnMouseMove(pointerX, pointerY);
    }
    if (next != old || !game)
        perlin::Log("display", "logical {}x{}, framebuffer {}x{}, content scale {}, pixel scale {}x{}",
                    next.logical.width, next.logical.height, next.pixels.width, next.pixels.height,
                    next.contentScale, next.X(1.0f), next.Y(1.0f));
}

void AppPlatform_SDL::PumpFrame() {
#ifdef PERLIN_UWP
    SyncUwpCursor();
    SDL_PumpEvents();
    SyncUwpWindowState();
    SyncUwpFullscreen();
    SDL_Event events[64];
    // Do not pump CoreDispatcher on every dequeue. A high-polling mouse
    // should not starve controller sampling or window/keyboard work.
    for (int batch = 0; batch < 16; ++batch) {
        const int count = SDL_PeepEvents(events, 64, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST);
        for (int i = 0; i < count; ++i)
            HandleEvent(events[i]);
        if (count < 64 || !isRunning)
            break;
    }
#else
    SyncNativeCursorCapture();
    SDL_Event e;
    while (SDL_PollEvent(&e))
        HandleEvent(e);
#endif
#ifdef PERLIN_MOBILE
    if (window) {
        const auto flags = SDL_GetWindowFlags(window);
        mobileFocused = (flags & SDL_WINDOW_INPUT_FOCUS) != 0;
        mobileMinimized = (flags & SDL_WINDOW_MINIMIZED) != 0;
    }
#endif
#ifdef PERLIN_IOS
    if (backgrounded && isRunning) {
        perlin::performance::SetForeground(false);
        if (SDL_WaitEventTimeout(&e, 50))
            HandleEvent(e);
        return;
    }
#endif
    if (args.headless) return;
#if !defined(PERLIN_UWP) && !defined(PERLIN_MOBILE) && !defined(__EMSCRIPTEN__)
    SyncDesktopFullscreen();
#endif
#ifdef SDL_PLATFORM_ANDROID
    // SDL clears this property on the Java UI thread before releasing its
    // ANativeWindow. Keep it locked until we hold our own reference.
    const SDL_PropertiesID props = SDL_GetWindowProperties(window);
    if (SDL_LockProperties(props)) {
        void* handle = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, nullptr);
        bool locked = true;
        const bool changed = androidSurface.Publish(handle, [this, handle, props, &locked] {
            RetainAndroidWindow(handle);
            SDL_UnlockProperties(props);
            locked = false;
            SyncWindowMetrics(true);
        });
        if (locked)
            SDL_UnlockProperties(props);
        if (changed)
            perlin::Log("sdl", "Android surface ready; rebuilding swapchain");
    } else {
        androidSurface.Publish(nullptr, [] {});
    }
    if (!androidSurface.Ready()) {
        perlin::performance::SetForeground(false);
        return;
    }
#endif
    perlin::performance::SetForeground(!args.hidden && WindowFocused() && !WindowMinimized());
    SyncWindowMetrics();
#if defined(PERLIN_UWP) || defined(PERLIN_MOBILE)
    if (WindowFocused() && !WindowMinimized()) {
#ifdef PERLIN_UWP
        SyncUwpRefresh();
#endif
        PumpGamepad();
    }
    else
        padLast = {};
#else
    PumpGamepad();
#endif

#if defined(SDL_PLATFORM_WIN32) && !defined(PERLIN_UWP)
    if (renderSurface) ResizeRenderSurface();
#endif

    {
        std::lock_guard lock(titleMutex);
        if (titleDirty) {
            SDL_SetWindowTitle(window, pendingTitle.c_str());
            titleDirty = false;
        }
    }

    if (game) {
        touch.Update(game->GetInput());
        game->GetInput().SetTouchInteract(touchMode && touch.TouchInteraction());
    }

    if (game) {
        perlin::Input& in = game->GetInput();
        const bool text = in.TextMode();
        if (text != textActive) {
            textActive = text;
#if defined(PERLIN_UWP) || defined(PERLIN_MOBILE)
            if (!text && padUiClick) {
                in.OnMouseUp(0, false);
                padUiClick = false;
            }
#endif
#ifdef PERLIN_UWP
            // Keep the most recent screen/gameplay capture request. Ending
            // text entry in a menu must not forcibly grab the physical mouse.
            SyncUwpCursor();
#else
            ApplyNativeCursorRequest();
#ifndef PERLIN_MOBILE
            if (!touchMode) {
                if (text)
                    SDL_StartTextInput(window);
                else
                    SDL_StopTextInput(window);
            }
#endif
#endif
        }

        if (in.TakeCursorCenter() && !cursorCaptured && !touchMode && !args.hidden) {
#ifdef PERLIN_UWP
            // WinRT does not implement pointer warping. Center only the
            // controller's virtual pointer; keep physical coordinates honest.
            if (in.ActiveDevice() == perlin::InputDevice::Gamepad) {
                const auto pixels = FramebufferExtent();
                pointerX = static_cast<float>(pixels.width) * 0.5f;
                pointerY = static_cast<float>(pixels.height) * 0.5f;
                pointerShown = true;
                in.OnMouseMove(pointerX, pointerY);
            }
#else
            int w = 0, h = 0;
            SDL_GetWindowSize(window, &w, &h);
            SDL_WarpMouseInWindow(window, static_cast<float>(w) * 0.5f, static_cast<float>(h) * 0.5f);
#endif
        }
#if defined(PERLIN_UWP) || defined(PERLIN_MOBILE)
        // Keep hardware text entry enabled in menus and chat; request the
        // screen keyboard only for a focused editable field.
        const bool wantText = (in.TextMode() || in.Keyboard()) && WindowFocused() && !WindowMinimized();
#ifdef PERLIN_MOBILE
        const bool wantSoft = wantText && in.Keyboard() &&
                              (touchMode || tvMode || in.ActiveDevice() == perlin::InputDevice::Gamepad);
#else
        const bool wantSoft = wantText && in.Keyboard() && in.ActiveDevice() != perlin::InputDevice::Mouse;
#endif
        if (keyboardRequested && (!wantText || wantSoft != softKeyboard)) {
            SDL_StopTextInput(window);
            keyboardRequested = false;
            keyboardShown = false;
        }
        if (wantText && !keyboardRequested) {
            SDL_SetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD, wantSoft ? "1" : "0");
            keyboardRequested = SDL_StartTextInput(window);
            softKeyboard = wantSoft;
            keyboardShown = keyboardRequested && SDL_ScreenKeyboardShown(window);
        }
#else
        if (touchMode) {
            const bool keyboard = in.Keyboard();
            if (!keyboard) {
                keyboardPending = 0;
                if (keyboardShown) {
                    keyboardShown = false;
                    SDL_StopTextInput(window);
                }
            } else if (keyboardPending > 0 && --keyboardPending == 0) {
                keyboardShown = true;
                SDL_StartTextInput(window);
            }
        }
#endif
    }

#ifdef PERLIN_UWP
    SyncUwpCursor();
#else
    ApplyNativeCursorRequest();
#endif
}

void AppPlatform_SDL::Run() {
#ifdef SDL_PLATFORM_ANDROID
    // Events wake SDL immediately. Bound idle touch and controller polling independently of rendering.
    const int pollMs = perlin::platform::LowMemoryAndroid() ? 8 : 2;
#endif
    while (isRunning) {
        PumpFrame();
        SDL_Event e;
#ifdef PERLIN_UWP
        // Keep the CoreWindow dispatcher responsive without tying input to
        // the render thread or refresh rate. Do not spin while suspended.
        if (isRunning && SDL_WaitEventTimeout(&e, 1))
            HandleEvent(e);
#elif defined(SDL_PLATFORM_ANDROID)
        if (isRunning && SDL_WaitEventTimeout(&e, WindowMinimized() ? 50 : pollMs))
            HandleEvent(e);
#else
        if (isRunning && SDL_WaitEventTimeout(&e, 2))
            HandleEvent(e);
#endif
    }
}

void AppPlatform_SDL::Shutdown() {
    if (game) {
        game->Shutdown();
        game.reset();
    }
#ifdef SDL_PLATFORM_ANDROID
    RetainAndroidWindow(nullptr);
#endif
    if (metalView) {
        SDL_Metal_DestroyView(static_cast<SDL_MetalView>(metalView));
        metalView = nullptr;
    }
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
        gamepad = nullptr;
    }
    if (window) {
#ifdef PERLIN_UWP
        SDL_SetWindowRelativeMouseMode(window, false);
#endif
        SDL_DestroyWindow(window);
        window = nullptr;
    }
    SDL_Quit();
}
