#include "client/features/servers/ServerStatusProbe.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <future>
#include <iostream>
#include <optional>
#include <vector>

namespace {
    using namespace std::chrono_literals;
    using perlin::SignalingRoute;
    using perlin::servers::ProbeServerStatus;

    void Check(bool success, const char* message) {
        if (!success) {
            std::cerr << message << '\n';
            std::exit(1);
        }
    }

    void CheckEarlyResponse(bool slowHttps) {
        std::promise<void> blocked;
        std::promise<void> release;
        std::promise<bool> published;
        auto started = blocked.get_future();
        auto unblocked = release.get_future();
        auto response = published.get_future();
        std::atomic<int> publications{0};
        auto query = std::async(std::launch::async, [&] {
            return ProbeServerStatus(
                {19132, 443, true, true},
                [&](SignalingRoute candidate) -> std::optional<bool> {
                    if (candidate.https == slowHttps) {
                        blocked.set_value();
                        unblocked.wait();
                    } else if (started.wait_for(3s) != std::future_status::ready) {
                        return std::nullopt;
                    }
                    return candidate.https;
                },
                [&](bool https, auto) {
                    if (++publications == 1)
                        published.set_value(https);
                },
                [] {
                    return false;
                });
        });
        const bool arrived = response.wait_for(4s) == std::future_status::ready;
        release.set_value();
        Check(query.get(), "the server should answer");
        Check(arrived && response.get() != slowHttps,
              "the faster scheme must publish while the other is stalled");
        Check(publications == 1, "a late response must not replace the first result");
    }
}

int main() {
    CheckEarlyResponse(true);
    CheckEarlyResponse(false);

    const auto joinRoutes = perlin::SignalingCandidates({19132, 443, true, true});
    Check(joinRoutes.size() == 4 && joinRoutes[0].https && joinRoutes[0].port == 19132 &&
              joinRoutes[1].https && joinRoutes[1].port == 443 && !joinRoutes[2].https &&
              joinRoutes[2].port == 19132 && !joinRoutes[3].https && joinRoutes[3].port == 80,
          "joins must retain their HTTPS-first fallback order");

    std::vector<uint16_t> attempted;
    const bool answered = ProbeServerStatus(
        {19132, 443, true, false},
        [&](SignalingRoute candidate) -> std::optional<int> {
            Check(candidate.https, "HTTPS-only addresses must stay on HTTPS");
            attempted.push_back(candidate.port);
            return std::nullopt;
        },
        [](int, auto) {
            Check(false, "exhausted candidates must not publish a success");
        },
        [] {
            return false;
        });
    Check(!answered && attempted == std::vector<uint16_t>{19132, 443},
          "HTTPS-only status must exhaust the original ports in order");
    std::cout << "server status probe tests passed\n";
}
