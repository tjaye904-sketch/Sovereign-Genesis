#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace sovereign::archive::detail {

struct SecureArchiveMetadata {
  std::size_t file_count{0};
  std::uint64_t bytes{0};
  std::size_t secrets_excluded{0};
  std::string checksum;
};

bool IsSafeArchiveEntry(const std::string& pathname, bool is_directory,
                        bool is_regular_file, bool is_symlink, bool is_hardlink);

bool CreateAuthenticatedArchive(
    const std::filesystem::path& source_root,
    const std::filesystem::path& output_bundle,
    const std::filesystem::path& work_dir,
    const std::string& passphrase,
    const std::string& format_magic,
    SecureArchiveMetadata& metadata,
    std::string& error);

bool VerifyAuthenticatedArchive(
    const std::filesystem::path& bundle,
    const std::filesystem::path& work_dir,
    const std::string& passphrase,
    const std::string& format_magic,
    SecureArchiveMetadata& metadata,
    std::string& error);

} // namespace sovereign::archive::detail
