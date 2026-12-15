#pragma once
#include "util/ServerAddress.hpp"

#include <atomic>
#include <chrono>
#include <future>
#include <system_error>
#include <utility>

namespace perlin::servers {
    // Public status requests carry no account or join data. Give the usual HTTP fallback its own
    // attempt so a stalled TLS handshake cannot delay the server list. Publish the first valid
    // response immediately and keep the probe's state alive until both attempts finish.
    template <class Probe, class Publish, class Cancelled>
    bool ProbeServerStatus(SignalingRoute route, Probe probe, Publish publish, Cancelled cancelled) {
        using Clock = std::chrono::steady_clock;
        const auto candidates = SignalingCandidates(route);
        std::atomic<bool> answered{false};
        const auto tryScheme = [&](bool https) {
            for (const SignalingRoute candidate : candidates) {
                if (candidate.https != https)
                    continue;
                if (answered.load() || cancelled())
                    return;
                const auto started = Clock::now();
                if (auto result = probe(candidate); result && !cancelled() && !answered.exchange(true)) {
                    const auto elapsed =
                        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started);
                    publish(std::move(*result), elapsed);
                    return;
                }
            }
        };

        const bool allowHttpFallback = route.https && route.httpFallback;
        std::future<void> http;
        if (allowHttpFallback) {
            try {
                http = std::async(std::launch::async, tryScheme, false);
            } catch (const std::system_error&) {
                // Retry inline if another worker could not be started.
            }
        }
        tryScheme(route.https);
        if (http.valid())
            http.get();
        else if (allowHttpFallback)
            tryScheme(false);
        return answered.load();
    }
}
