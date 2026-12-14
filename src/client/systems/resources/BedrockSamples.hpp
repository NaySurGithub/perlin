#pragma once
#include <string>

namespace perlin {
    class ThreadPool;
    class BedrockSamples {
    public:
        enum class RefreshState { Idle, Checking, Pending, Downloading, Staged, Done, CheckFailed, Failed };

        // Called before any UI, block palette or resource readers are started.
        static void PrepareStartup(const std::string& targetDir);
        static bool Ensure(const std::string& targetDir);
        static bool Available(const std::string& targetDir);
        // The network check and staged download are independent of required assets.
        static void CheckForRefresh(const std::string& targetDir);
        static void TickRefresh(const std::string& targetDir, bool menu, ThreadPool& workers);
        static void CancelRefresh();
        // Non-blocking snapshot for the asset screen.
        static RefreshState GetRefreshState();
    };
}
