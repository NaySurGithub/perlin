#include "client/systems/renderer/FrameGenPacer.hpp"
#include "util/GamePerformance.hpp"

#include <cmath>
#include <thread>

namespace perlin {
    namespace {
        double Ms(FrameGenPacer::Clock::duration d) {
            return std::chrono::duration<double, std::milli>(d).count();
        }
        FrameGenPacer::Clock::duration FromMs(double ms) {
            return std::chrono::duration_cast<FrameGenPacer::Clock::duration>(
                std::chrono::duration<double, std::milli>(ms));
        }
    }

    void FrameGenPacer::SleepUntil(Clock::time_point due) {
        if (due <= Clock::now() || performance::TryWaitUntil(due))
            return;
        if (due - Clock::now() > std::chrono::microseconds(1500))
            std::this_thread::sleep_until(due - std::chrono::milliseconds(1));
        while (Clock::now() < due)
            std::this_thread::yield();
    }

    int FrameGenPacer::BudgetTotal(int requested, double realMs, double generatedMs, double targetHz) {
        if (!std::isfinite(realMs) || !std::isfinite(generatedMs) || !std::isfinite(targetHz) ||
            realMs <= 0.0 || realMs > 40.0 || generatedMs < 0.0 || targetHz <= 0.0)
            return 1;
        const double baseHz = 1000.0 / realMs;
        if (baseHz >= targetHz * 0.90)
            return 1;
        const double cost = std::max(0.2, generatedMs);
        // Limit predicted loss of real-frame throughput to about 13%. The wall-time
        // sample includes swapchain waits, so a blocking backend backs off as well.
        const double budget = realMs * 0.15;
        const int affordable = 1 + static_cast<int>(std::min(3.0, std::floor(budget / cost)));
        const int useful = std::max(1, static_cast<int>(std::min(4.0, std::floor(targetHz / baseHz + 0.12))));
        return std::clamp(std::min({requested, affordable, useful}), 1, 4);
    }

    int FrameGenPacer::RecommendTotal(int requested, double targetHz) const {
        if (samples < 4 || cooldown)
            return 1;
        return BudgetTotal(requested, workMs, PredictedGeneratedMs(), targetHz);
    }

    void FrameGenPacer::ObserveGeneratedGpuMs(double ms) {
        if (!std::isfinite(ms) || ms <= 0.0) return;
        // Rise immediately on expensive frames, decay slowly on cheap ones.
        generatedGpuMs = std::max(ms, generatedGpuMs * 0.90);
        if (ms > workMs * 0.15) cooldown = std::max(cooldown, 90u);
    }

    void FrameGenPacer::NoteShown(Clock::time_point t) {
        if (tracking && lastShown != Clock::time_point{} && shownIntervals.size() < 8192)
            shownIntervals.push_back(Ms(t - lastShown));
        lastShown = t;
    }

    void FrameGenPacer::RealFrame(Clock::time_point now, int frames, double work) {
        NoteShown(now);
        if (std::isfinite(work) && work > 0.0) {
            const double sample = std::clamp(work, 0.5, 250.0);
            if (samples == 0) workMs = sample;
            else workMs += (sample - workMs) * 0.15;
            if (samples < 4) ++samples;
        }
        if (!cooldown && generatedGpuMs > workMs * 0.15) cooldown = 90;
        if (cooldown && --cooldown == 0) {
            generatedMs = std::min(generatedMs, 0.8); // occasional retry after a transient stall
            generatedGpuMs = 0.0;
        }
        anchor = now;
        total = work > 40.0 || cooldown ? 1 : std::clamp(frames, 1, 4);
        next = total > 1 ? 1 : 0;
    }

    int FrameGenPacer::Pump(Clock::time_point idleUntil, const Present& present) {
        int shown = 0;
        const double interval = workMs / std::max(1, total);
        while (next > 0 && next < total) {
            const auto now = Clock::now();
            const auto due = anchor + FromMs(interval * next);
            const bool fitsIdle = std::max(now, due) + FromMs(std::max(0.2, PredictedGeneratedMs())) <= idleUntil;
            // Do not create a burst of synthetic frames when real rendering is uncapped.
            if (!fitsIdle && (shown != 0 || idleUntil != anchor))
                break;
            if (fitsIdle && due > now)
                SleepUntil(due);
            const auto start = Clock::now();
            if (fitsIdle && start + FromMs(PredictedGeneratedMs()) > idleUntil)
                break; // scheduler woke late; don't steal time from the next real frame
            const int effectiveTotal = fitsIdle ? total : 2;
            const double phase = std::clamp(fitsIdle ? Ms(start - anchor) / std::max(0.5, workMs)
                                                    : 0.5,
                                            0.01, 0.75);
            if (!present(next, effectiveTotal, phase))
                break;
            const auto end = Clock::now();
            const double cost = std::max(0.2, Ms(end - start));
            generatedMs += (cost - generatedMs) * 0.25;
            NoteShown(end);
            ++shown;
            ++generatedShown;
            ++next;
            if (cost > std::max(0.2, workMs * 0.15)) {
                cooldown = 90;
                break;
            }
        }
        next = 0;
        return shown;
    }
}
