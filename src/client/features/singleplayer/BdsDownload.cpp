#include "client/features/singleplayer/BdsInstallInternal.hpp"
#ifdef PERLIN_BDS_PROCESS
#include "network/Http.hpp"
#include <httplib.h>

namespace perlin::bds {
    using detail::IsLink;
    using detail::Replace;
    namespace {
        struct DownloadCleanup {
            fs::path path;
            ~DownloadCleanup() { std::error_code ec; fs::remove(path, ec); }
        };
        bool RedirectStatus(int status) { return status == 301 || status == 302 || status == 303 || status == 307 || status == 308; }
        bool HttpsParts(const std::string& url, std::string& origin, std::string& path) {
            if (!url.starts_with("https://") || url.size() > 4096 || url.find_first_of("\r\n\\#") != std::string::npos) return false;
            const auto slash = url.find('/', 8);
            if (slash == std::string::npos || slash == 8) return false;
            origin = url.substr(0, slash); path = url.substr(slash);
            return origin.find('@') == std::string::npos && origin.find('?') == std::string::npos;
        }
    }
    bool detail::Download(const Release& release, const fs::path& target, const std::atomic<bool>& cancelled,
                      const InstallProgress& progress, std::string& error) {
        std::string url = release.Url();
        auto temp = target; temp += ".part";
        if (IsLink(temp) || IsLink(target)) { error = "Unsafe BDS cache path."; return false; }
        DownloadCleanup cleanup{temp};
        for (int hop = 0; hop < 8 && !cancelled; ++hop) {
            std::string origin, path;
            if (!HttpsParts(url, origin, path)) { error = "BDS download redirected to an invalid or non-HTTPS URL."; return false; }
            std::ofstream out(temp, std::ios::binary | std::ios::trunc);
            if (!out) { error = "Cannot write the BDS download. Check free disk space."; return false; }
            httplib::Client cli(origin);
            http::UseSystemCa(cli);
            cli.enable_server_certificate_verification(true);
            cli.enable_server_hostname_verification(true);
            cli.set_follow_location(false);
            cli.set_connection_timeout(15);
            cli.set_read_timeout(20);
            cli.set_write_timeout(15);
            cli.set_default_headers({{"User-Agent", "Perlin"}});
            int status = 0;
            uint64_t total = 0, done = 0;
            std::string location;
            bool invalidSize = false;
            progress("Downloading BDS " + std::string(release.version) + "...", -1.0f);
            auto res = cli.Get(path, httplib::Headers{{"Accept-Encoding", "identity"}},
                [&](const httplib::Response& r) {
                    status = r.status;
                    if (RedirectStatus(status)) { location = r.get_header_value("Location"); return false; }
                    if (status != 200 || cancelled) return false;
                    if (r.has_header("Content-Length")) {
                        const auto text = r.get_header_value("Content-Length");
                        auto [p, e] = std::from_chars(text.data(), text.data() + text.size(), total);
                        invalidSize = e != std::errc{} || p != text.data() + text.size() || !total || total > kMaxArchive;
                    }
                    return !invalidSize;
                },
                [&](const char* data, size_t size) {
                    if (cancelled || size > kMaxArchive - done || (total && size > total - done)) return false;
                    out.write(data, static_cast<std::streamsize>(size));
                    const auto before = done;
                    done += size;
                    if ((before >> 20) != (done >> 20) || done == total) progress("Downloading BDS " + std::string(release.version) + " (" +
                             std::to_string(done >> 20) + (total ? " / " + std::to_string(total >> 20) : "") + " MiB)",
                             total ? 0.65f * float(done) / float(total) : -1.0f);
                    return out.good();
                });
            out.close();
            if (cancelled) { error = "BDS installation cancelled."; return false; }
            if (RedirectStatus(status) && !location.empty()) {
                if (location.starts_with("//")) url = "https:" + location;
                else if (location.starts_with('/')) url = origin + location;
                else url = location;
                continue;
            }
            if (invalidSize || !res || status != 200 || !out || !done || (total && total != done)) {
                error = "BDS download failed" + (status ? " (HTTP " + std::to_string(status) + ")" : " (network or TLS error)") +
                        ". Reopen the world to retry; no world files were changed.";
                return false;
            }
            progress("Verifying official BDS archive...", 0.66f);
            if (Sha256File(temp, cancelled) != release.sha256) {
                error = cancelled ? "BDS installation cancelled." : "BDS archive SHA-256 mismatch. Download rejected; try again.";
                return false;
            }
            if (!Replace(temp, target)) { error = "Cannot commit the verified BDS archive."; return false; }
            return true;
        }
        error = cancelled ? "BDS installation cancelled." : "Too many BDS download redirects.";
        return false;
    }
}
#endif
