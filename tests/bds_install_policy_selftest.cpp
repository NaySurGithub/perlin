#include "client/features/singleplayer/BdsInstallPolicy.hpp"
#include "network/Transport.hpp"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <iostream>

int main() {
    using namespace perlin::bds;
    static_assert(kLinuxRelease.protocol == perlin::kBedrockProtocol);
    static_assert(kWindowsRelease.protocol == perlin::kBedrockProtocol);
    assert(kLinuxRelease.Url() == "https://www.minecraft.net/bedrockdedicatedserver/bin-linux/bedrock-server-1.26.66.1.zip");
    assert(kWindowsRelease.Url() == "https://www.minecraft.net/bedrockdedicatedserver/bin-win/bedrock-server-1.26.66.1.zip");
    assert(kLinuxRelease.sha256.size() == 64 && kWindowsRelease.sha256.size() == 64);
    assert(CanUpgrade("", "1.26.66.1"));
    assert(CanUpgrade("1.26.9.1", "1.26.66.1"));
    assert(CanUpgrade("1.26.66.1", "1.26.66.1"));
    assert(!CanUpgrade("1.27.0.1", "1.26.66.1"));
    assert(!CanUpgrade("1.26.66.2", "1.26.66.1"));
    for (auto v : {"1.26.66", "1.26.66.1.2", "1..66.1", "1.26.-66.1", "x.26.66.1", "1.26.66.99999999999999"})
        assert(!VersionParts(v));
    for (auto bad : {"", "/tmp/file", "../file", "a/../file", "a/./file", "a//file", "C:/file", "a\\b",
                     "a:stream", "nul.txt", "A/COM1", "lpt9.json", "a/space ", "a/end.", "a/?", "a\nfile", "a//"})
        assert(!ArchivePath(bad));
    for (auto name : {"bedrock_server", "bedrock_server.exe", "resource_packs/vanilla/manifest.json", "a/b/", "allowlist.json"})
        assert(ArchivePath(name));
    for (auto name : {"worlds/abc/db", "WORLDS/abc/db", ".bds-cache/staging", "keys/private", "guest-libs/lib.so", "bds.log", "Backups/x"})
        assert(ProtectedTree(*ArchivePath(name)));
    assert(!ProtectedTree(*ArchivePath("resource_packs/vanilla/manifest.json")));
    assert(MutableConfig(*ArchivePath("server.properties")));
    assert(MutableConfig(*ArchivePath("ALLOWLIST.JSON")));
    assert(!MutableConfig(*ArchivePath("resource_packs/vanilla/manifest.json")));
    std::cout << "BDS release/path policy selftest: ok\n";
}
