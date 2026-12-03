#pragma once
#include "client/features/singleplayer/BdsInstallPolicy.hpp"
#include <atomic>
#include <functional>
#include <memory>

#if (defined(_WIN32) && !defined(PERLIN_UWP) && defined(_WIN64)) || \
    (defined(__linux__) && !defined(__ANDROID__) && (defined(__x86_64__) || defined(__aarch64__) || \
     (defined(__riscv) && __riscv_xlen == 64) || defined(__loongarch64)))
#define PERLIN_BDS_PROCESS 1
#endif

namespace perlin::bds {
    using InstallProgress = std::function<void(const std::string&, float)>;
    // Holds an OS lock through the BDS child lifetime. No stale lock after a
    // process crash; cancellation releases the worker's lock on return.
    class InstallLease {
    public:
        ~InstallLease();
        InstallLease(const InstallLease&) = delete;
        InstallLease& operator=(const InstallLease&) = delete;
        static std::unique_ptr<InstallLease> Acquire(const fs::path& root, std::string& error);
    private:
        InstallLease() = default;
        void* handle = nullptr;
        int fd = -1;
    };
    // Caller must hold the lease and have already obtained explicit consent.
    // Download/extract only on the connection worker, never on the UI thread.
    bool EnsureInstalled(const fs::path& root, const std::atomic<bool>& cancelled,
                         const InstallProgress& progress, std::string& error);
#ifdef PERLIN_BDS_PROCESS
    // Shared with offline archive/installation regression tests.
    std::string Sha256File(const fs::path& file, const std::atomic<bool>& cancelled);
    bool ExtractArchive(const fs::path& archive, const fs::path& stage, const Release& release,
                        const std::atomic<bool>& cancelled, const InstallProgress& progress, std::string& error);
    bool Activate(const fs::path& root, const fs::path& stage, const Release& release,
                  const std::atomic<bool>& cancelled, const InstallProgress& progress, std::string& error);
#endif
}
