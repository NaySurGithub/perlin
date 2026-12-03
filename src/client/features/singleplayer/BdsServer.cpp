#include "client/features/singleplayer/BdsServer.hpp"
#include "client/systems/storage/BdsConfiguration.hpp"
#include "client/features/singleplayer/BdsLevelSettings.hpp"
#include "client/features/singleplayer/BdsRuntime.hpp"
#include "util/Paths.hpp"
#include "util/Log.hpp"
#include <cstdlib>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <thread>

// Box64 translates the Linux x86-64 binary; platform support is shared with the installer.
#ifdef PERLIN_BDS_PROCESS
#include <SDL3/SDL.h>
#include "network/NetherNet.hpp"
#endif

namespace perlin {
    namespace fs = std::filesystem;
    namespace {
        constexpr const char* kMarker = ".perlin-software";
#if defined(_WIN32)
        constexpr const char* kExecutable = "bedrock_server.exe";
#else
        constexpr const char* kExecutable = "bedrock_server";
#endif
        uint16_t LocalPort() {
            return static_cast<uint16_t>(std::uniform_int_distribution<int>(49152, 65000)(
                []() -> std::mt19937& { static thread_local std::mt19937 rng(std::random_device{}()); return rng; }()));
        }
#if defined(PERLIN_BDS_PROCESS)
#if defined(__linux__) && !defined(__x86_64__)
        bds::Runtime FindRuntime(const fs::path& root) {
#if defined(__aarch64__)
            constexpr auto machine = bds::ElfMachine::AArch64;
#elif defined(__riscv)
            constexpr auto machine = bds::ElfMachine::RiscV;
#else
            constexpr auto machine = bds::ElfMachine::LoongArch;
#endif
            const char* path = std::getenv("PATH");
            return bds::ResolveBox64(fs::u8path(paths::ExeDir()), root, path ? path : "", machine);
        }
#endif
        std::string Utf8(const fs::path& path) {
            const auto s = path.u8string();
            return std::string(s.begin(), s.end());
        }

#endif
    }

    BdsServer::BdsServer(std::string root, screen::WorldLaunch world, int viewDistance)
        : root(std::move(root)), world(std::move(world)), viewDistance(viewDistance), port(LocalPort()) {}
    BdsServer::~BdsServer() { Stop(); }

    std::string BdsServer::Check(const std::string& root, const screen::WorldLaunch& world) {
#if !defined(PERLIN_BDS_PROCESS)
        (void)root; (void)world;
        return "BDS cannot run locally here. Select Perlite in More.";
#else
        if (!bds::SafeFolder(world.folder) || !bds::SafeProperty(world.seedText))
            return "Invalid world name or seed.";
        if (!bds::ValidValues(bds::SettingsPage::Properties, world.bdsProperties) ||
            !bds::ValidValues(bds::SettingsPage::Rules, world.bdsRules) ||
            !bds::ValidValues(bds::SettingsPage::Experiments, world.bdsExperiments))
            return "Invalid BDS world settings.";
        if (world.fresh && (world.flat || world.bonusChest || world.hardcore || !world.structures))
            return "These world options require Perlite (More > Software).";
        std::error_code ec;
        const auto dir = fs::absolute(fs::u8path(root), ec);
        if (ec) return "Cannot resolve Perlin's singleplayer directory.";
#if defined(__linux__)
        if (dir.string().find(':') != std::string::npos)
            return "BDS cannot use a data folder containing a colon on Linux.";
#if !defined(__x86_64__)
        if (auto runtime = FindRuntime(dir); !runtime.error.empty())
            return runtime.error;
#endif
#endif
        return {};
#endif
    }

    BdsServer::SetupStatus BdsServer::Status() const {
        std::lock_guard lock(statusMutex);
        return {starting.load(), statusText, statusProgress};
    }
    void BdsServer::SetStatus(const std::string& text, float progress) {
        std::lock_guard lock(statusMutex);
        statusText = text;
        statusProgress = progress;
    }

    bool BdsServer::Start(const std::string& ownerXuid, const std::string& ownerName, std::string& error) {
#if !defined(PERLIN_BDS_PROCESS)
        (void)ownerXuid; (void)ownerName;
        error = Check(root, world);
        starting = false;
        return false;
#else
        using namespace std::chrono_literals;
        struct StartingGuard { std::atomic<bool>& flag; ~StartingGuard() { flag = false; } } guard{starting};
        starting = true;
        if (cancelled) { error = "BDS startup cancelled."; return false; }
        if (auto issue = Check(root, world); !issue.empty()) { error = std::move(issue); return false; }
        if (!bds::SafeOwner(ownerXuid, ownerName)) { error = "Could not resolve the authenticated BDS owner's XUID and gamertag."; return false; }
        try {
            NetherNetServerInfo info;
            std::string probeError;
            {
                std::lock_guard lock(mutex);
                if (process) {
                    if (!SDL_WaitProcess(process, false, nullptr)) return !cancelled;
                    error = "BDS exited; return to the world list and try again (see perlin.log).";
                    StopProcessLocked();
                    installLease.reset();
                    return false;
                }
            }
            const auto dir = fs::absolute(fs::u8path(root));
            auto lease = bds::InstallLease::Acquire(dir, error);
            if (!lease || !bds::EnsureInstalled(dir, cancelled,
                    [this](const std::string& text, float progress) { SetStatus(text, progress); }, error))
                return false;
            if (cancelled) { error = "BDS startup cancelled."; return false; }
            if (NetherNet::ProbeLocal("127.0.0.1", port, info, probeError, 1)) {
                error = "BDS local port is occupied. Reopen the world to choose another port.";
                return false;
            }
            const auto save = dir / "worlds" / fs::u8path(world.folder);
            const auto pendingFile = save / bds::kPendingSettings;
            bool bootstrap = false;
            {
                std::lock_guard lock(mutex);
                if (cancelled) { error = "BDS startup cancelled."; return false; }
                // A fresh world must not target an existing database.
                if (world.fresh && fs::exists(save / "level.dat")) {
                    error = "A world already exists at this location. Reopen it from the world list.";
                    return false;
                }
                fs::create_directories(save);
                std::ofstream marker(save / kMarker, std::ios::trunc);
                marker << "BDS\n";
                marker.close();
                if (world.fresh && (!bds::WriteWorldProperties(save, world.bdsProperties) ||
                    (bds::NeedsLevelSettings(world) && !bds::WritePendingSettings(save, world)))) {
                    error = "Could not save BDS world options."; return false;
                }
                if (!world.fresh) world.bdsProperties = bds::ReadWorldProperties(save);
                if (!marker || !bds::WriteProperties(dir, world, viewDistance, port) ||
                    !bds::WriteOwnerFiles(dir, ownerXuid, ownerName)) {
                    error = "Could not write BDS world configuration and owner permissions."; return false;
                }
                // Recover an interrupted initialization before launching. Never edit
                // level.dat while BDS owns its database, or alter a normal existing save.
                if (fs::exists(pendingFile)) {
                    if (!bds::ReadPendingSettings(save, world)) { error = "Invalid pending BDS world options."; return false; }
                    if (fs::exists(save / "level.dat")) {
                        SetStatus("Applying saved world options...", -1.0f);
                        if (!bds::WriteLevelSettings(save, world) || !fs::remove(pendingFile)) {
                            error = "Could not restore pending BDS world options (original level.dat preserved)."; return false;
                        }
                    } else bootstrap = true;
                }
                SetStatus(bootstrap ? "Generating new BDS world..." : "Starting Bedrock Dedicated Server...", -1.0f);
                installLease = std::move(lease);
                if (!StartProcessLocked(dir, error)) { installLease.reset(); return false; }
            }
            const auto ready = [&] {
                const auto deadline = std::chrono::steady_clock::now() + 180s;
                while (!cancelled && std::chrono::steady_clock::now() < deadline) {
                    {
                        std::lock_guard lock(mutex);
                        if (!process || SDL_WaitProcess(process, false, nullptr)) {
                            error = "BDS stopped during startup (see perlin.log).";
                            return false;
                        }
                    }
                    if (NetherNet::ProbeLocal("127.0.0.1", port, info, probeError, 1) && !cancelled &&
                        (!bootstrap || fs::is_regular_file(save / "level.dat"))) return true;
                    std::this_thread::sleep_for(250ms);
                }
                error = cancelled ? "BDS startup cancelled." : "BDS startup timed out (see perlin.log).";
                return false;
            };
            if (ready()) {
                if (!bootstrap) return true;
                // BDS creates its own canonical level.dat. For options not available
                // in server.properties, stop the unopened world, patch only selected
                // NBT fields, and start again before the first player joins.
                bool restarted = false;
                {
                    std::lock_guard lock(mutex);
                    SetStatus("Applying game rules and experiments...", -1.0f);
                    if (!StopProcessLocked()) error = "BDS did not shut down cleanly while preparing the world.";
                    else if (cancelled) error = "BDS startup cancelled.";
                    else if (!bds::WriteLevelSettings(save, world) || !fs::remove(pendingFile))
                        error = "Could not apply BDS world options; original level.dat preserved.";
                    else {
                        SetStatus("Starting configured BDS world...", -1.0f);
                        restarted = StartProcessLocked(dir, error);
                    }
                }
                if (restarted && ready()) return true;
            }
        } catch (const std::exception& e) { error = std::string("BDS startup: ") + e.what(); }
        Stop();
        return false;
#endif
    }

#ifdef PERLIN_BDS_PROCESS
    bool BdsServer::StartProcessLocked(const fs::path& dir, std::string& error) {
        const auto cwd = Utf8(dir);
        const auto binary = Utf8(dir / kExecutable);
#if defined(__linux__) && !defined(__x86_64__)
        const auto runtime = FindRuntime(dir);
        if (!runtime.error.empty()) { error = runtime.error; return false; }
        const std::string box = Utf8(runtime.executable);
        const char* args[] = {box.c_str(), binary.c_str(), nullptr};
        Log("singleplayer", "BDS runtime: {} ({})", box, runtime.bundled ? "bundled" : "external");
#else
        const char* args[] = {binary.c_str(), nullptr};
#endif
        const auto props = SDL_CreateProperties();
        auto* env = SDL_CreateEnvironment(true);
        bool configured = props && env;
#if defined(__linux__)
        if (env) {
#if defined(__x86_64__)
            constexpr const char* libraryPath = "LD_LIBRARY_PATH";
#else
            // Keep guest x86-64 libraries out of the native Box64 loader search path.
            constexpr const char* libraryPath = "BOX64_LD_LIBRARY_PATH";
#endif
            const char* previous = SDL_GetEnvironmentVariable(env, libraryPath);
#if defined(__x86_64__)
            const std::string libs = cwd + (previous && *previous ? ":" + std::string(previous) : "");
#else
            const std::string libs = bds::GuestLibraryPath(dir, runtime.guestLibraries, previous ? previous : "");
            if (runtime.bundled) {
                // Keep the managed runtime independent of a system-wide Box64
                // profile. Cache translated blocks, but leave BDS's guest ABI intact.
                const auto cache = dir / ".box64-cache";
                std::error_code cacheError;
                fs::create_directories(cache, cacheError);
                const auto set = [&](const char* key, const char* value) {
                    configured = SDL_SetEnvironmentVariable(env, key, value, true) && configured;
                };
                set("BOX64_NORCFILES", "1");
                set("BOX64_DYNAREC", "1");
                set("BOX64_DYNAREC_STRONGMEM", "2");
                set("BOX64_DYNACACHE", cacheError ? "0" : "1");
                if (!cacheError) {
                    set("BOX64_DYNACACHE_FOLDER", Utf8(cache).c_str());
                    set("BOX64_DYNACACHE_LIMIT", "512");
                }
            }
#endif
            configured = SDL_SetEnvironmentVariable(env, libraryPath, libs.c_str(), true) && configured;
        }
#endif
        if (configured) {
            configured = SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, args) &&
                SDL_SetStringProperty(props, SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING, cwd.c_str()) &&
                SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, env) &&
                SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP) &&
                SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP) &&
                SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
        }
#ifdef _WIN32
        // SDL's Windows backend uses CREATE_NO_WINDOW for this property.
        // Unlike the Unix double-fork path, it retains the process handle and
        // the explicitly requested stdin/stdout pipes for stop/wait.
        if (configured) configured = SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true);
#endif
        if (configured) process = SDL_CreateProcessWithProperties(props);
        if (!process) error = std::string("Could not start BDS (check runtime/Box64): ") + SDL_GetError();
        if (env) SDL_DestroyEnvironment(env);
        if (props) SDL_DestroyProperties(props);
        if (!process) return false;
        auto* stream = SDL_GetProcessOutput(process);
        if (!stream || !SDL_GetProcessInput(process)) {
            error = "BDS process did not provide its console pipes.";
            SDL_KillProcess(process, true);
            SDL_WaitProcess(process, true, nullptr);
            SDL_DestroyProcess(process);
            process = nullptr;
            return false;
        }
        stopLog = false;
        logThread = std::thread([this, stream] { PumpLog(stream); });
        return true;
    }

    void BdsServer::PumpLog(SDL_IOStream* stream) {
        using namespace std::chrono_literals;
        // SDL process pipes are nonblocking. Keep them drained even while the
        // render thread is paused or the server is flushing its world to disk.
        char bytes[4096];
        std::string pending;
        for (;;) {
            const auto count = SDL_ReadIO(stream, bytes, sizeof bytes);
            if (count) {
                pending.append(bytes, count);
                size_t start = 0;
                for (auto end = pending.find('\n'); end != std::string::npos; end = pending.find('\n', start)) {
                    auto line = pending.substr(start, end - start);
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    Log("bds", "{}", line);
                    start = end + 1;
                }
                pending.erase(0, start);
                if (pending.size() >= 16384) { Log("bds", "{}", pending); pending.clear(); }
                continue;
            }
            const auto status = SDL_GetIOStatus(stream);
            if (stopLog || status == SDL_IO_STATUS_EOF || status == SDL_IO_STATUS_ERROR) break;
            std::this_thread::sleep_for(20ms);
        }
        if (!pending.empty()) Log("bds", "{}", pending);
    }

    bool BdsServer::StopProcessLocked() {
        using namespace std::chrono_literals;
        if (!process) return true;
        bool graceful = false;
        int code = 0;
        if (!SDL_WaitProcess(process, false, &code)) {
            if (auto* input = SDL_GetProcessInput(process)) {
                const std::string stop = "stop\n";
                const auto deadline = std::chrono::steady_clock::now() + 2s;
                size_t sent = 0;
                while (sent < stop.size() && std::chrono::steady_clock::now() < deadline) {
                    sent += SDL_WriteIO(input, stop.data() + sent, stop.size() - sent);
                    if (sent < stop.size()) std::this_thread::sleep_for(20ms);
                }
                SDL_FlushIO(input);
            }
            const auto deadline = std::chrono::steady_clock::now() + 20s;
            while (!SDL_WaitProcess(process, false, &code) && std::chrono::steady_clock::now() < deadline)
                std::this_thread::sleep_for(100ms);
            graceful = SDL_WaitProcess(process, false, &code) && code == 0;
            if (!graceful && !SDL_WaitProcess(process, false, nullptr)) {
                Log("bds", "Graceful stop timed out; terminating local BDS.");
                SDL_KillProcess(process, true);
                SDL_WaitProcess(process, true, nullptr);
            }
        }
        stopLog = true;
        if (logThread.joinable()) logThread.join();
        SDL_DestroyProcess(process);
        process = nullptr;
        return graceful;
    }
#endif

    void BdsServer::Stop() {
        cancelled = true;
        starting = false;
#if defined(PERLIN_BDS_PROCESS)
        std::lock_guard lock(mutex);
        StopProcessLocked();
        installLease.reset();
#endif
    }
}
