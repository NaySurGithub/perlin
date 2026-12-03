#pragma once

#include "client/features/singleplayer/WorldLaunch.hpp"
#include "client/features/singleplayer/BdsInstaller.hpp"
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

struct SDL_Process;
struct SDL_IOStream;

namespace perlin {
    // Owns a managed BDS installation/child. The normal Bedrock session joins its loopback endpoint.
    class BdsServer {
    public:
        BdsServer(std::string root, screen::WorldLaunch world, int viewDistance);
        ~BdsServer();
        BdsServer(const BdsServer&) = delete;
        BdsServer& operator=(const BdsServer&) = delete;
        static std::string Check(const std::string& root, const screen::WorldLaunch& world);
        bool Start(const std::string& ownerXuid, const std::string& ownerName, std::string& error);
        void Stop();
        uint16_t Port() const { return port; }
        struct SetupStatus { bool starting; std::string text; float progress; };
        SetupStatus Status() const;
        bool Starting() const { return starting.load(); }

    private:
        std::string root;
        screen::WorldLaunch world;
        int viewDistance;
        uint16_t port;
        std::atomic<bool> cancelled{false}, starting{false};
        std::mutex mutex;
        mutable std::mutex statusMutex;
        std::string statusText = "Preparing Bedrock Dedicated Server...";
        float statusProgress = -1.0f;
        void SetStatus(const std::string& text, float progress);
        std::unique_ptr<bds::InstallLease> installLease;
        SDL_Process* process = nullptr;
        // Process output belongs to SDL; the logger must finish before the process is destroyed.
        std::thread logThread;
        std::atomic<bool> stopLog{false};
        bool StartProcessLocked(const std::filesystem::path& dir, std::string& error);
        bool StopProcessLocked();
        void PumpLog(SDL_IOStream* stream);
    };
}
