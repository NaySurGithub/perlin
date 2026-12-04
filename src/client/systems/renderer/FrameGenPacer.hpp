#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace perlin {
    class FrameGenPacer {
    public:
        using Clock = std::chrono::steady_clock;
        using Present = std::function<bool(int index, int total, double phase)>;

        // Requested multipliers are ceilings, never a reason to reduce real-frame FPS.
        static int BudgetTotal(int requested, double realMs, double generatedMs, double targetHz);
        int RecommendTotal(int requested, double targetHz) const;
        void ObserveGeneratedGpuMs(double ms);
        double PredictedGeneratedMs() const { return std::max(generatedMs, generatedGpuMs); }
        void RealFrame(Clock::time_point now, int total, double workMs);
        // Additional presents can use the existing real-frame cap's idle time. Outside
        // that window submit at most one, without sleeping or delaying input polling.
        int Pump(Clock::time_point idleUntil, const Present& present);
        void Cancel() { next = 0; }
        double WorkMs() const { return workMs; }
        uint64_t GeneratedShown() const { return generatedShown; }
        static void SleepUntil(Clock::time_point due);

        void TrackPacing(bool on) {
            if (tracking != on) shownIntervals.clear();
            tracking = on;
        }
        std::span<const double> ShownIntervals() const { return shownIntervals; }
        void ClearShownIntervals() { shownIntervals.clear(); }

    private:
        void NoteShown(Clock::time_point t);
        int total = 1, next = 0;
        unsigned samples = 0, cooldown = 0;
        uint64_t generatedShown = 0;
        bool tracking = false;
        std::vector<double> shownIntervals;
        Clock::time_point lastShown, anchor;
        double workMs = 16.0, generatedMs = 0.8, generatedGpuMs = 0.0;
    };
}
