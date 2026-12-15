#pragma once

namespace perlin::display {
    struct StartupWindowObservation {
        bool visible = false;
        bool minimized = false;
        bool onMonitor = true;
    };

    struct StartupWindowPlan {
        bool show = false;
        bool restore = false;
        bool center = false;
    };

    // The launcher can supply a hidden/minimized show command. Recover only at
    // startup, never repeatedly raise a window the player has already seen.
    constexpr StartupWindowPlan PlanStartupWindow(bool hidden, bool headless, bool shownBefore,
                                                  bool firstAttempt, StartupWindowObservation state) {
        if (hidden || headless)
            return {};
        if (shownBefore) {
            // A backend can hide the native window during initialization.
            // A player-minimized window is different and must stay minimized.
            return {!state.visible && !state.minimized, false, false};
        }
        return {firstAttempt || !state.visible, state.minimized, !state.onMonitor};
    }
}
