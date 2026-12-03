#pragma once
#include "client/features/singleplayer/BdsInstaller.hpp"
#ifdef PERLIN_BDS_PROCESS
namespace perlin::bds::detail {
    bool IsLink(const fs::path& path);
    bool Directory(const fs::path& dir);
    bool Parents(const fs::path& root, const fs::path& relative, bool create);
    bool Replace(const fs::path& from, const fs::path& to);
    bool Download(const Release& release, const fs::path& target, const std::atomic<bool>& cancelled,
                  const InstallProgress& progress, std::string& error);
    bool EnsureRelease(const fs::path& root, const Release& release, const std::atomic<bool>& cancelled,
                       const InstallProgress& progress, std::string& error);
}
#endif
