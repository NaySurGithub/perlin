#include "client/systems/resources/BedrockSamples.hpp"
#include "client/systems/resources/SampleDownload.hpp"
#include "client/systems/resources/SampleRevision.hpp"
#include "client/systems/resources/AssetJobs.hpp"
#include "util/ThreadPool.hpp"
#include "util/Log.hpp"
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <vector>

#ifndef PERLIN_SAMPLES_REVISION
#define PERLIN_SAMPLES_REVISION ""
#endif

namespace fs = std::filesystem;
namespace perlin {
    namespace {
        constexpr const char* kMarker = ".ready4";
        enum class RefreshState { Idle, Checking, Pending, Downloading, Staged, Done, CheckFailed, Failed };
        std::atomic<RefreshState> refreshState{RefreshState::Idle};
        // Published before the release-store of Pending and then immutable.
        std::string refreshRevision;

        bool Complete(const fs::path& repo) {
            std::error_code ec;
            for (const char* name : {"resource_pack/blocks.json", "resource_pack/textures/terrain_texture.json",
                                     "metadata/vanilladata_modules/mojang-blocks.json", "resource_pack/ui/hud_screen.json",
                                     "resource_pack/textures/ui/hotbar_0.png"})
                if (!fs::is_regular_file(repo / name, ec) || fs::file_size(repo / name, ec) == 0 || ec)
                    return false;
            return fs::is_directory(repo / "behavior_pack/blocks", ec);
        }

        bool Cached(const fs::path& root) {
#ifdef __EMSCRIPTEN__
            return Complete(root / "repo");
#else
            std::error_code ec;
            return Complete(root / "repo") &&
                   (fs::is_regular_file(root / kMarker, ec) || !samples::ReadRevision(root / "repo").empty());
#endif
        }

        bool RemoveRefreshTree(const fs::path& path, const std::atomic<bool>& cancel) {
            std::error_code ec;
            if (!fs::exists(path, ec)) return !ec;
            std::vector<fs::path> dirs;
            for (fs::recursive_directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec)) {
                if (cancel) return false;
                if (it->is_directory(ec) && !it->is_symlink(ec)) dirs.push_back(it->path());
                else if (!ec) fs::remove(it->path(), ec);
                if (ec) return false;
            }
            if (ec) return false;
            for (auto it = dirs.rbegin(); it != dirs.rend(); ++it) {
                if (cancel) return false;
                fs::remove(*it, ec);
                if (ec) return false;
            }
            if (cancel) return false;
            fs::remove(path, ec);
            return !ec;
        }

        bool StageSnapshot(const fs::path& root, const std::string& revision, assets::Job& job, bool optional) {
            const auto staging = root / ".refresh";
            std::error_code ec;
            if (job.bytes.cancel) return false;
            if (samples::ReadRevision(staging / "repo") == revision && Complete(staging / "repo"))
                return true;
            // Never write any part of an optional download into the active cache.
            if (optional) {
                if (!RemoveRefreshTree(staging, job.bytes.cancel)) return false;
            } else {
                fs::remove_all(staging, ec);
                if (ec) return false;
            }
            if (job.bytes.cancel) return false;
            return DownloadPinnedSamples(staging.string(), revision, job, optional) && !job.bytes.cancel &&
                   Complete(staging / "repo") && samples::WriteRevision(staging / "repo", revision);
        }

        bool ActivateStaged(const fs::path& root) {
            const auto staged = root / ".refresh" / "repo";
            const auto revision = samples::ReadRevision(staged);
            if (revision.empty() || (Cached(root) && revision == samples::ReadRevision(root / "repo")) || !Complete(staged))
                return false;
            if (!samples::Publish(root, staged)) {
                Log("samples", "could not activate staged revision {}; retaining the existing cache", revision);
                return false;
            }
            std::ofstream(root / kMarker).close();
            Log("samples", "activated samples revision {}", revision);
            return true;
        }
    }

    void BedrockSamples::PrepareStartup(const std::string& targetDir) {
#ifndef __EMSCRIPTEN__
        const fs::path root(targetDir);
        samples::Recover(root);
        ActivateStaged(root);
        const std::string cached = samples::ReadRevision(root / "repo");
        constexpr std::string_view buildRevision = PERLIN_SAMPLES_REVISION;
        if (samples::ValidRevision(buildRevision) && cached != buildRevision)
            Log("samples", "cache revision {} differs from build snapshot {}; checking upstream asynchronously",
                cached.empty() ? "untracked" : cached, buildRevision);
#endif
    }

    bool BedrockSamples::Available(const std::string& targetDir) {
        return !assets::Busy(assets::Samples()) && Cached(targetDir);
    }

    bool BedrockSamples::Ensure(const std::string& targetDir) {
        auto& job = assets::Samples();
        const fs::path root(targetDir);
        if (Cached(root)) {
            job.stage = assets::Stage::Done;
            return true;
        }
#ifdef __EMSCRIPTEN__
        job.stage = assets::Stage::Failed;
        return false;
#else
        job.stage = assets::Stage::Checking;
        const std::string upstream = LatestSamplesRevision();
        if (!upstream.empty() && StageSnapshot(root, upstream, job, false)) {
            // This is the required first-install job. No existing readers can use an incomplete cache.
            std::error_code ec;
            fs::remove_all(root / ".previous-repo", ec);
            if (!ec && ActivateStaged(root)) {
                job.stage = assets::Stage::Done;
                return true;
            }
        }
        // Legacy fallback when a commit cannot be obtained or fetched.
        for (int attempt = 0; attempt < 3; ++attempt) {
            if (DownloadSamples(targetDir) && Complete(root / "repo")) {
                std::error_code ec;
                fs::remove(root / "repo" / ".upstream-revision", ec);
                std::ofstream(root / kMarker).close();
                job.stage = assets::Stage::Done;
                return true;
            }
        }
        job.stage = assets::Stage::Failed;
        return false;
#endif
    }

    void BedrockSamples::CheckForRefresh(const std::string& targetDir) {
#ifndef __EMSCRIPTEN__
        auto expected = RefreshState::Idle;
        if (!refreshState.compare_exchange_strong(expected, RefreshState::Checking)) return;
        const fs::path root(targetDir);
        const std::string cached = samples::ReadRevision(root / "repo");
        const std::string upstream = LatestSamplesRevision();
        if (upstream.empty()) {
            Log("samples", "upstream revision check failed; keeping the existing cache");
            refreshState = RefreshState::CheckFailed;
            return;
        }
        if (!samples::NeedsRefresh(true, cached, upstream)) {
            Log("samples", "cache revision {} is current", cached);
            refreshState = RefreshState::Done;
            return;
        }
        if (samples::ReadRevision(root / ".refresh" / "repo") == upstream && Complete(root / ".refresh" / "repo")) {
            Log("samples", "samples {} already staged; restart to activate", upstream);
            refreshState = RefreshState::Staged;
            return;
        }
        refreshRevision = upstream;
        Log("samples", "upstream revision {} available; will stage it at the main menu", upstream);
        refreshState = RefreshState::Pending;
#endif
    }

    std::string BedrockSamples::RefreshStatus() {
        const auto state = refreshState.load();
        switch (state) {
        case RefreshState::Checking:
            return "Samples: checking...";
        case RefreshState::Pending:
            return "Samples: update queued";
        case RefreshState::Downloading: {
            const auto& job = assets::SamplesRefresh();
            const auto stage = job.stage.load();
            if (stage == assets::Stage::Checking || stage == assets::Stage::Idle)
                return "Samples: preparing...";
            const bool extracting = stage == assets::Stage::Extracting;
            const auto byteTotal = job.bytes.total.load();
            const bool countFiles = extracting || !byteTotal;
            const auto total = countFiles ? job.filesTotal.load() : byteTotal;
            const auto done = countFiles ? job.filesDone.load() : job.bytes.done.load();
            const std::string label = extracting ? "Samples: unpacking" : "Samples: downloading";
            if (!total)
                return label + "...";
            const int percent = static_cast<int>(100.0 * static_cast<double>(std::min(done, total)) /
                                                 static_cast<double>(total));
            return label + " " + std::to_string(percent) + "%";
        }
        case RefreshState::Staged:
            return "Samples: restart to apply";
        case RefreshState::CheckFailed:
            return "Samples: check failed";
        case RefreshState::Failed:
            return "Samples: update failed";
        case RefreshState::Idle:
        case RefreshState::Done:
            return {};
        }
        return {};
    }

    void BedrockSamples::CancelRefresh() {
        if (refreshState == RefreshState::Downloading)
            assets::SamplesRefresh().bytes.cancel = true;
    }

    void BedrockSamples::TickRefresh(const std::string& targetDir, bool menu, ThreadPool& workers) {
#ifndef __EMSCRIPTEN__
        if (!menu) {
            CancelRefresh();
            return;
        }
        auto expected = RefreshState::Pending;
        if (refreshState.load() != expected) return;
        auto& job = assets::SamplesRefresh();
        job.bytes.cancel = false;
        job.bytes.done = 0;
        job.bytes.total = 0;
        job.filesDone = 0;
        job.filesTotal = 0;
        job.stage = assets::Stage::Checking;
        if (!refreshState.compare_exchange_strong(expected, RefreshState::Downloading)) return;
        if (!workers.TrySubmit([targetDir] {
            const fs::path root(targetDir);
            auto& job = assets::SamplesRefresh();
            Log("samples", "staging revision {} in the menu", refreshRevision);
            // Clean an old rollback tree only here, never on the render/startup thread.
            const bool staged = RemoveRefreshTree(root / ".previous-repo", job.bytes.cancel) &&
                                StageSnapshot(root, refreshRevision, job, true);
            const bool cancelled = job.bytes.cancel;
            job.stage = staged ? assets::Stage::Done : (cancelled ? assets::Stage::Idle : assets::Stage::Failed);
            if (staged) {
                Log("samples", "samples {} staged; will activate on next launch", refreshRevision);
                refreshState = RefreshState::Staged;
            } else {
                // Retry a cancelled update when the user returns to the menu. A network
                // failure waits until the next launch instead of looping every frame.
                if (cancelled)
                    Log("samples", "refresh interrupted; will retry in the menu");
                else
                    Log("samples", "refresh failed; keeping the existing cache and retrying next launch");
                refreshState = cancelled ? RefreshState::Pending : RefreshState::Failed;
            }
        })) {
            job.stage = assets::Stage::Idle;
            refreshState = RefreshState::Pending;
        }
#endif
    }
}
