#include "client/features/singleplayer/BdsInstallInternal.hpp"
#ifdef PERLIN_BDS_PROCESS
#include <miniz.h>
#include <set>

namespace perlin::bds {
    using detail::IsLink;
    using detail::Directory;
    using detail::Parents;
    namespace {
        size_t ReadZip(void* opaque, mz_uint64 offset, void* dest, size_t size) {
            auto& in = *static_cast<std::ifstream*>(opaque);
            in.clear(); in.seekg(static_cast<std::streamoff>(offset));
            if (!in) return 0;
            in.read(static_cast<char*>(dest), static_cast<std::streamsize>(size));
            return static_cast<size_t>(in.gcount());
        }
        struct ZipWriter { std::ofstream out; const std::atomic<bool>& cancel; uint64_t written = 0; };
        size_t WriteZip(void* opaque, mz_uint64 offset, const void* data, size_t size) {
            auto& writer = *static_cast<ZipWriter*>(opaque);
            if (writer.cancel || offset != writer.written) return 0;
            writer.out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
            if (!writer.out) return 0;
            writer.written += size;
            return size;
        }
    }
    bool ExtractArchive(const fs::path& archive, const fs::path& stage, const Release& release,
                        const std::atomic<bool>& cancelled, const InstallProgress& progress, std::string& error) {
        if (IsLink(archive) || !Directory(stage) || !fs::is_empty(stage)) { error = "Unsafe BDS extraction directory."; return false; }
        std::ifstream in(archive, std::ios::binary);
        if (!in) { error = "Cannot open verified BDS archive."; return false; }
        const auto length = fs::file_size(archive);
        if (!length || length > kMaxArchive) { error = "Invalid BDS archive size."; return false; }
        mz_zip_archive zip{};
        zip.m_pRead = ReadZip; zip.m_pIO_opaque = &in;
        if (!mz_zip_reader_init(&zip, length, 0)) { error = "Invalid BDS ZIP archive."; return false; }
        struct ZipGuard { mz_zip_archive& zip; ~ZipGuard() { mz_zip_reader_end(&zip); } } guard{zip};
        const mz_uint count = mz_zip_reader_get_num_files(&zip);
        if (!count || count > kMaxEntries) { error = "Invalid BDS archive file count."; return false; }
        uint64_t total = 0;
        std::set<std::string> seen;
        for (mz_uint i = 0; i < count; ++i) {
            if (cancelled) { error = "BDS installation cancelled."; return false; }
            mz_zip_archive_file_stat st{};
            if (!mz_zip_reader_file_stat(&zip, i, &st) || st.m_uncomp_size > kMaxExtracted - total) {
                error = "Invalid or oversized BDS ZIP entry."; return false;
            }
            total += st.m_uncomp_size;
            const auto length = mz_zip_reader_get_filename(&zip, i, nullptr, 0);
            if (!length || length > 1025) { error = "Invalid BDS archive filename."; return false; }
            std::string name(length, '\0');
            if (mz_zip_reader_get_filename(&zip, i, name.data(), length) != length) { error = "Invalid BDS archive filename."; return false; }
            name.pop_back();
            const auto rel = ArchivePath(name);
            const unsigned type = (st.m_external_attr >> 16) & 0170000u;
            if (!rel || (type && type != 0100000u && type != 0040000u) || st.m_is_encrypted) {
                error = "Unsafe path, link or encrypted file in BDS archive."; return false;
            }
            const auto generic = rel->generic_u8string();
            auto key = Lower(std::string(generic.begin(), generic.end()));
            if (!seen.insert(key).second) { error = "Duplicate BDS archive path."; return false; }
            if (ProtectedTree(*rel)) continue;
            const auto dest = stage / *rel;
            if (!Parents(stage, *rel, true)) { error = "Cannot create BDS archive directories."; return false; }
            if (st.m_is_directory) {
                if (!Directory(dest)) { error = "Conflicting BDS archive directory."; return false; }
                continue;
            }
            if (fs::exists(dest)) { error = "Conflicting BDS archive entry."; return false; }
            ZipWriter writer{std::ofstream(dest, std::ios::binary | std::ios::trunc), cancelled};
            if (!writer.out || !mz_zip_reader_extract_to_callback(&zip, i, WriteZip, &writer, 0) || writer.written != st.m_uncomp_size) {
                error = cancelled ? "BDS installation cancelled." : "BDS extraction failed (corrupt ZIP or disk full)."; return false;
            }
            writer.out.close();
            if (!writer.out) { error = "Cannot finish writing BDS file."; return false; }
#if !defined(_WIN32)
            if (*rel == fs::path(release.executable) || (st.m_external_attr >> 16 & 0111u))
                fs::permissions(dest, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec, fs::perm_options::add);
#endif
            if (i % 16 == 0) progress("Extracting BDS " + std::string(release.version) + "...", 0.68f + 0.20f * float(i) / float(count));
        }
        if (!ValidExecutable(stage / fs::path(release.executable), release) || !fs::is_regular_file(stage / "server.properties")) {
            error = "The archive does not contain the expected BDS executable and configuration."; return false;
        }
        return true;
    }
}
#endif
