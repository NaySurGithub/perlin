#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace perlin::update {
    enum class Package { Archive, AppImage, Msi, Setup, Deb, Flatpak, Apk, Ipa, Xbox };

    std::string PackageAsset(Package package, std::string_view platformAsset);
    bool UsesInstaller(Package package);
    std::string LocalFileUrl(const std::filesystem::path& path);
    bool IsReleaseCommit(std::string_view commit);
    bool IsReleaseTag(std::string_view tag);
    bool VerifyPackage(const std::filesystem::path& path, std::string_view digest);
}
