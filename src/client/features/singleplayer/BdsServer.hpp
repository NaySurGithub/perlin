#pragma once

#include "client/features/singleplayer/WorldLaunch.hpp"
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

struct SDL_Process;
struct SDL_IOStream;

namespace perlin {
    // Owns a single, user-installed BDS child. The normal Bedrock session joins its loopback endpoint.
    class BdsServer {
    public:
        BdsServer(std::string root, screen::WorldLaunch world, int viewDistance);
        ~BdsServer();
        BdsServer(const BdsServer&) = delete;
        BdsServer& operator=(const BdsServer&) = delete;
        static std::string Check(const std::string& root, const screen::WorldLaunch& world);
        bool Start(std::string& error);
        void Stop();
        uint16_t Port() const { return port; }
        bool Starting() const { return starting.load(); }

    private:
        std::string root;
        screen::WorldLaunch world;
        int viewDistance;
        uint16_t port;
        std::atomic<bool> cancelled{false}, starting{false};
        std::mutex mutex;
        SDL_Process* process = nullptr;
        SDL_IOStream* output = nullptr;
    };
}
