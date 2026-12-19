#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <string_view>

namespace scene_test {
    using Clock = std::chrono::steady_clock;
    inline double Ms(Clock::time_point t) {
        return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
    }
    inline int Setting(const char* key, int fallback, int lo, int hi) {
        const char* raw = std::getenv(key);
        if (!raw || !*raw)
            return fallback;
        const auto* end = raw + std::string_view(raw).size();
        int value = 0;
        auto parsed = std::from_chars(raw, end, value);
        if (parsed.ec != std::errc{} || parsed.ptr != end || value < lo || value > hi) {
            std::fprintf(stderr, "%s must be between %d and %d\n", key, lo, hi);
            std::exit(2);
        }
        return value;
    }

    inline void Report(const char* name, std::vector<double> samples, uint64_t checksum) {
        std::sort(samples.begin(), samples.end());
        double sum = 0;
        for (double v : samples)
            sum += v;
        std::printf(
            "%s samples=%zu total_ms=%.3f mean_ms=%.6f p50_ms=%.6f p99_ms=%.6f max_ms=%.6f checksum=%llu\n",
            name, samples.size(), sum, sum / samples.size(), samples[samples.size() / 2],
            samples[(samples.size() - 1) * 99 / 100], samples.back(),
            static_cast<unsigned long long>(checksum));
    }
}
