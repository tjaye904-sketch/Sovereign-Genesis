#include "secure_archive.hpp"
#include "secure_random.hpp"

#include <archive.h>
#include <archive_entry.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>

#include <algorithm>
#include <cerrno>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#endif
#include <array>
#include <fstream>
#include <limits>
#include <memory>
#include <set>
#include <sstream>
#include <vector>

namespace sovereign::archive::detail {
namespace {
constexpr int kIterations = 600000;
constexpr std::size_t kSaltBytes = 16;
constexpr std::size_t kNonceBytes = 12;
constexpr std::size_t kTagBytes = 16;
constexpr std::size_t kKeyBytes = 32;
constexpr std::size_t kHeaderLimit = 8192;
constexpr std::size_t kIoChunk = 64 * 1024;

std::string Hex(const unsigned char* data, std::size_t size) {
  static constexpr char digits[] = "0123456789abcdef";
  std::string out(size * 2, '0');
  for (std::size_t i = 0; i < size; ++i) {
    out[i * 2] = digits[data[i] >> 4];
    out[i * 2 + 1] = digits[data[i] & 15];
  }
  return out;
}

bool Unhex(const std::string& text, unsigned char* out, std::size_t size) {
  if (text.size() != size * 2) return false;
  auto nibble = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  for (std::size_t i = 0; i < size; ++i) {
    const int hi = nibble(text[i * 2]);
    const int lo = nibble(text[i * 2 + 1]);
    if (hi < 0 || lo < 0) return false;
    out[i] = static_cast<unsigned char>((hi << 4) | lo);
  }
  return true;
}

bool SafeRelative(const std::filesystem::path& path) {
  if (path.empty() || path.is_absolute() || path.has_root_name()) return false;
  for (const auto& part : path) {
    const auto value = part.string();
    if (value.empty() || value == "." || value == ".." ||
        value.find('\\') != std::string::npos) return false;
  }
  return true;
}

bool DigestTree(const std::filesystem::path& root, SecureArchiveMetadata& metadata) {
  EVP_MD_CTX* raw = EVP_MD_CTX_new();
  if (!raw) return false;
  std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(raw, EVP_MD_CTX_free);
  if (EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr) != 1) return false;

  auto update_u64 = [&](std::uint64_t value) {
    std::array<unsigned char, 8> encoded{};
    for (int i = 7; i >= 0; --i) {
      encoded[static_cast<std::size_t>(i)] = static_cast<unsigned char>(value & 0xff);
      value >>= 8;
    }
    return EVP_DigestUpdate(ctx.get(), encoded.data(), encoded.size()) == 1;
  };

  std::vector<std::filesystem::path> paths;
  std::error_code ec;
  const auto root_status = std::filesystem::symlink_status(root, ec);
  if (ec || !std::filesystem::is_directory(root_status) || std::filesystem::is_symlink(root_status))
    return false;
  for (std::filesystem::recursive_directory_iterator it(root), end; it != end; it.increment(ec)) {
    if (ec) return false;
    const auto status = it->symlink_status(ec);
    if (ec || std::filesystem::is_symlink(status)) return false;
    if (std::filesystem::is_directory(status) || std::filesystem::is_regular_file(status))
      paths.push_back(it->path());
    else return false;
  }
  std::sort(paths.begin(), paths.end());
  metadata.file_count = 0;
  metadata.bytes = 0;
  for (const auto& path : paths) {
    const auto status = std::filesystem::symlink_status(path, ec);
    if (ec) return false;
    const auto relative = path.lexically_relative(root).generic_string();
    if (relative.empty()) return false;
    const bool regular = std::filesystem::is_regular_file(status);
    const unsigned char type = regular ? 'F' : 'D';
    if (EVP_DigestUpdate(ctx.get(), &type, 1) != 1 ||
        !update_u64(static_cast<std::uint64_t>(relative.size())) ||
        EVP_DigestUpdate(ctx.get(), relative.data(), relative.size()) != 1)
      return false;
    if (regular) {
      const auto expected_size = std::filesystem::file_size(path, ec);
      if (ec || !update_u64(expected_size) ||
          metadata.bytes > std::numeric_limits<std::uint64_t>::max() - expected_size)
        return false;
      std::ifstream input(path, std::ios::binary);
      if (!input) return false;
      std::array<char, kIoChunk> buffer{};
      std::uint64_t read_total = 0;
      while (input) {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto count = static_cast<std::size_t>(input.gcount());
        if (count && EVP_DigestUpdate(ctx.get(), buffer.data(), count) != 1) return false;
        read_total += count;
      }
      if (!input.eof() || read_total != expected_size) return false;
      metadata.bytes += expected_size;
      ++metadata.file_count;
    }
  }
  std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
  unsigned int length = 0;
  if (EVP_DigestFinal_ex(ctx.get(), digest.data(), &length) != 1 || length != 32) return false;
  metadata.checksum = Hex(digest.data(), length);
  return true;
}

bool WriteTar(const std::filesystem::path& root, const std::filesystem::path& tar_path) {
  struct archive* writer = archive_write_new();
  if (!writer) return false;
  bool ok = archive_write_add_filter_none(writer) == ARCHIVE_OK &&
      archive_write_set_format_pax_restricted(writer) == ARCHIVE_OK &&
      archive_write_open_filename(writer, tar_path.c_str()) == ARCHIVE_OK;
  std::vector<std::filesystem::path> paths{root};
  std::error_code ec;
  for (std::filesystem::recursive_directory_iterator it(root), end; ok && it != end; it.increment(ec)) {
    if (ec) { ok = false; break; }
    paths.push_back(it->path());
  }
  std::sort(paths.begin(), paths.end());
  for (const auto& path : paths) {
    if (!ok) break;
    const auto status = std::filesystem::symlink_status(path, ec);
    if (ec || std::filesystem::is_symlink(status)) { ok = false; break; }
    const auto relative = path == root ? std::string("state")
        : std::string("state/") + path.lexically_relative(root).generic_string();
    if (!SafeRelative(relative)) { ok = false; break; }
    const bool directory = std::filesystem::is_directory(status);
    if (!directory && !std::filesystem::is_regular_file(status)) { ok = false; break; }
    struct archive_entry* entry = archive_entry_new();
    if (!entry) { ok = false; break; }
    archive_entry_set_pathname(entry, relative.c_str());
    archive_entry_set_filetype(entry, directory ? AE_IFDIR : AE_IFREG);
    archive_entry_set_perm(entry, directory ? 0700 : 0600);
    archive_entry_set_uid(entry, 0);
    archive_entry_set_gid(entry, 0);
    archive_entry_set_mtime(entry, 0, 0);
    const auto size = directory ? std::uint64_t{0} : std::filesystem::file_size(path, ec);
    if (ec || size > static_cast<std::uint64_t>(std::numeric_limits<la_int64_t>::max()))
      ok = false;
    archive_entry_set_size(entry, static_cast<la_int64_t>(size));
    if (ok && archive_write_header(writer, entry) != ARCHIVE_OK) ok = false;
    if (ok && !directory) {
      std::ifstream input(path, std::ios::binary);
      std::array<char, kIoChunk> buffer{};
      if (!input) ok = false;
      while (ok && input) {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto count = input.gcount();
        if (count > 0 && archive_write_data(writer, buffer.data(),
              static_cast<std::size_t>(count)) != count) ok = false;
      }
      if (!input.eof()) ok = false;
    }
    archive_entry_free(entry);
  }
  if (archive_write_close(writer) != ARCHIVE_OK) ok = false;
  if (archive_write_free(writer) != ARCHIVE_OK) ok = false;
  return ok;
}

std::string MakeHeader(const std::string& magic, const SecureArchiveMetadata& metadata,
                       const std::string& salt, const std::string& nonce,
                       std::uint64_t payload_bytes) {
  std::ostringstream out;
  out << magic << '\n'
      << "format=2\ncipher=AES-256-GCM\nkdf=PBKDF2-HMAC-SHA256\n"
      << "iterations=" << kIterations << '\n'
      << "salt=" << salt << '\n'
      << "nonce=" << nonce << '\n'
      << "files=" << metadata.file_count << '\n'
      << "bytes=" << metadata.bytes << '\n'
      << "secrets_excluded=" << metadata.secrets_excluded << '\n'
      << "checksum=" << metadata.checksum << '\n'
      << "payload_bytes=" << payload_bytes << "\n\n";
  return out.str();
}

class ExclusiveOutputFile {
public:
  explicit ExclusiveOutputFile(const std::filesystem::path& output) {
    const auto parent = output.parent_path().empty()
        ? std::filesystem::path(".") : output.parent_path();
    if (output.filename().empty()) return;
    for (unsigned attempt = 0; attempt < 32; ++attempt) {
      std::array<unsigned char, 8> random{};
      if (!sovereign::common::FillSecureRandomBytes(random)) return;
      const auto candidate = parent / ("." + output.filename().string() +
          ".partial-" + Hex(random.data(), random.size()));
#ifdef _WIN32
      fd_ = ::_open(candidate.string().c_str(),
          _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY,
          _S_IREAD | _S_IWRITE);
#else
      fd_ = ::open(candidate.c_str(),
          O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
          S_IRUSR | S_IWUSR);
#endif
      if (fd_ >= 0) {
        path_ = candidate;
        return;
      }
      if (errno != EEXIST) return;
    }
  }

  ~ExclusiveOutputFile() {
    (void)Close();
    if (!path_.empty()) {
      std::error_code ec;
      std::filesystem::remove(path_, ec);
    }
  }

  explicit operator bool() const noexcept { return fd_ >= 0; }

  bool Write(const void* data, std::size_t size) {
    const auto* bytes = static_cast<const unsigned char*>(data);
    std::size_t offset = 0;
    while (offset < size) {
#ifdef _WIN32
      const auto chunk = static_cast<unsigned int>(std::min<std::size_t>(
          size - offset, static_cast<std::size_t>(std::numeric_limits<unsigned int>::max())));
      const int count = ::_write(fd_, bytes + offset, chunk);
#else
      const auto count = ::write(fd_, bytes + offset, size - offset);
#endif
      if (count < 0 && errno == EINTR) continue;
      if (count <= 0) return false;
      offset += static_cast<std::size_t>(count);
    }
    return true;
  }

  bool Sync() {
#ifdef _WIN32
    return fd_ >= 0 && ::_commit(fd_) == 0;
#else
    return fd_ >= 0 && ::fsync(fd_) == 0;
#endif
  }

  bool Close() {
    if (fd_ < 0) return true;
#ifdef _WIN32
    const int result = ::_close(fd_);
#else
    const int result = ::close(fd_);
#endif
    fd_ = -1;
    return result == 0;
  }

  bool Commit(const std::filesystem::path& output) {
    if (fd_ < 0 || !Close()) return false;
    std::error_code ec;
    std::filesystem::rename(path_, output, ec);
    if (ec) return false;
#ifndef _WIN32
    const auto parent = output.parent_path().empty()
        ? std::filesystem::path(".") : output.parent_path();
    const int directory_fd = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (directory_fd < 0) return false;
    const bool synced = ::fsync(directory_fd) == 0;
    ::close(directory_fd);
    if (!synced) return false;
#endif
    path_.clear();
    return true;
  }

private:
  std::filesystem::path path_;
  int fd_{-1};
};

bool EncryptTar(const std::filesystem::path& tar_path, const std::filesystem::path& output,
                const std::string& passphrase, const std::string& magic,
                SecureArchiveMetadata& metadata) {
  std::error_code size_error;
  const auto payload_bytes = std::filesystem::file_size(tar_path, size_error);
  if (size_error) return false;
  std::array<unsigned char, kSaltBytes> salt{};
  std::array<unsigned char, kNonceBytes> nonce{};
  std::array<unsigned char, kKeyBytes> key{};
  if (!sovereign::common::FillSecureRandomBytes(salt) ||
      !sovereign::common::FillSecureRandomBytes(nonce) ||
      passphrase.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()) ||
      PKCS5_PBKDF2_HMAC(passphrase.data(), static_cast<int>(passphrase.size()),
          salt.data(), static_cast<int>(salt.size()), kIterations, EVP_sha256(),
          static_cast<int>(key.size()), key.data()) != 1) return false;
  const auto header = MakeHeader(magic, metadata, Hex(salt.data(), salt.size()),
                                 Hex(nonce.data(), nonce.size()), payload_bytes);
  std::ifstream input(tar_path, std::ios::binary);
  ExclusiveOutputFile encrypted(output);
  EVP_CIPHER_CTX* raw = EVP_CIPHER_CTX_new();
  if (!input || !encrypted || !raw) {
    if (raw) EVP_CIPHER_CTX_free(raw);
    OPENSSL_cleanse(key.data(), key.size());
    return false;
  }
  std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)> ctx(raw, EVP_CIPHER_CTX_free);
  int aad_length = 0;
  bool ok = EVP_EncryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr) == 1 &&
      EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_IVLEN, static_cast<int>(nonce.size()), nullptr) == 1 &&
      EVP_EncryptInit_ex(ctx.get(), nullptr, nullptr, key.data(), nonce.data()) == 1 &&
      EVP_EncryptUpdate(ctx.get(), nullptr, &aad_length,
          reinterpret_cast<const unsigned char*>(header.data()),
          static_cast<int>(header.size())) == 1;
  if (ok) ok = encrypted.Write(header.data(), header.size());
  std::array<unsigned char, kIoChunk + EVP_MAX_BLOCK_LENGTH> out{};
  std::array<char, kIoChunk> in{};
  while (ok && input) {
    input.read(in.data(), static_cast<std::streamsize>(in.size()));
    const int count = static_cast<int>(input.gcount());
    if (count <= 0) break;
    int produced = 0;
    ok = EVP_EncryptUpdate(ctx.get(), out.data(), &produced,
        reinterpret_cast<const unsigned char*>(in.data()), count) == 1;
    if (ok && produced > 0)
      ok = encrypted.Write(out.data(), static_cast<std::size_t>(produced));
  }
  int final_count = 0;
  if (ok) ok = input.eof() && EVP_EncryptFinal_ex(ctx.get(), out.data(), &final_count) == 1;
  if (ok && final_count)
    ok = encrypted.Write(out.data(), static_cast<std::size_t>(final_count));
  std::array<unsigned char, kTagBytes> tag{};
  if (ok) ok = EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_GET_TAG,
      static_cast<int>(tag.size()), tag.data()) == 1;
  if (ok) ok = encrypted.Write(tag.data(), tag.size());
  if (ok) ok = encrypted.Sync();
  OPENSSL_cleanse(key.data(), key.size());
  if (!ok) return false;
  return encrypted.Commit(output);
}

bool DecryptTar(const std::filesystem::path& bundle, const std::filesystem::path& tar_path,
                const std::string& passphrase, const std::string& magic,
                SecureArchiveMetadata& metadata) {
  std::ifstream input(bundle, std::ios::binary);
  if (!input) return false;
  std::string header;
  std::array<unsigned char, kSaltBytes> salt{};
  std::array<unsigned char, kNonceBytes> nonce{};
  std::uint64_t payload_bytes = 0;
  // Parse a bounded, fixed-order authenticated header.
  std::string line;
  if (!std::getline(input, line) || line != magic) return false;
  header = line + '\n';
  std::vector<std::string> fields;
  while (std::getline(input, line)) {
    if (line.empty()) { header += '\n'; break; }
    if (header.size() + line.size() + 1 > kHeaderLimit) return false;
    header += line + '\n';
    fields.push_back(line);
  }
  if (!input || fields.size() != 11) return false;
  const std::array<std::string, 4> fixed = {
    "format=2", "cipher=AES-256-GCM", "kdf=PBKDF2-HMAC-SHA256", "iterations=600000"
  };
  for (std::size_t i = 0; i < fixed.size(); ++i) if (fields[i] != fixed[i]) return false;
  auto field = [&](std::size_t i, const char* key, std::string& value) {
    const std::string prefix(key);
    if (fields[i].rfind(prefix, 0) != 0) return false;
    value = fields[i].substr(prefix.size());
    return !value.empty();
  };
  std::string salt_text, nonce_text, files, bytes, excluded, checksum, payload;
  if (!field(4, "salt=", salt_text) || !field(5, "nonce=", nonce_text) ||
      !field(6, "files=", files) || !field(7, "bytes=", bytes) ||
      !field(8, "secrets_excluded=", excluded) || !field(9, "checksum=", checksum) ||
      !field(10, "payload_bytes=", payload) ||
      !Unhex(salt_text, salt.data(), salt.size()) ||
      !Unhex(nonce_text, nonce.data(), nonce.size()) || checksum.size() != 64) return false;
  try {
    metadata.file_count = static_cast<std::size_t>(std::stoull(files));
    metadata.bytes = std::stoull(bytes);
    metadata.secrets_excluded = static_cast<std::size_t>(std::stoull(excluded));
    payload_bytes = std::stoull(payload);
  } catch (...) { return false; }
  metadata.checksum = checksum;
  std::error_code ec;
  const auto total_size = std::filesystem::file_size(bundle, ec);
  const auto header_size = static_cast<std::uint64_t>(header.size());
  if (ec || total_size < header_size || total_size - header_size < kTagBytes ||
      payload_bytes != total_size - header_size - kTagBytes)
    return false;

  std::array<unsigned char, kKeyBytes> key{};
  if (passphrase.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()) ||
      PKCS5_PBKDF2_HMAC(passphrase.data(), static_cast<int>(passphrase.size()),
          salt.data(), static_cast<int>(salt.size()), kIterations, EVP_sha256(),
          static_cast<int>(key.size()), key.data()) != 1) return false;
  EVP_CIPHER_CTX* raw = EVP_CIPHER_CTX_new();
  if (!raw) { OPENSSL_cleanse(key.data(), key.size()); return false; }
  std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)> ctx(raw, EVP_CIPHER_CTX_free);
  std::ofstream plaintext(tar_path, std::ios::binary | std::ios::trunc);
  int aad_length = 0;
  bool ok = plaintext &&
      EVP_DecryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr) == 1 &&
      EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_IVLEN, static_cast<int>(nonce.size()), nullptr) == 1 &&
      EVP_DecryptInit_ex(ctx.get(), nullptr, nullptr, key.data(), nonce.data()) == 1 &&
      EVP_DecryptUpdate(ctx.get(), nullptr, &aad_length,
          reinterpret_cast<const unsigned char*>(header.data()),
          static_cast<int>(header.size())) == 1;
  std::array<unsigned char, kIoChunk + EVP_MAX_BLOCK_LENGTH> out{};
  std::array<unsigned char, kIoChunk> in{};
  std::uint64_t remaining = payload_bytes;
  while (ok && remaining) {
    const auto wanted = static_cast<std::streamsize>(std::min<std::uint64_t>(remaining, in.size()));
    input.read(reinterpret_cast<char*>(in.data()), wanted);
    const auto got = input.gcount();
    if (got != wanted) { ok = false; break; }
    int produced = 0;
    ok = EVP_DecryptUpdate(ctx.get(), out.data(), &produced, in.data(), static_cast<int>(got)) == 1;
    if (ok) plaintext.write(reinterpret_cast<const char*>(out.data()), produced);
    remaining -= static_cast<std::uint64_t>(got);
  }
  std::array<unsigned char, kTagBytes> tag{};
  if (ok) {
    input.read(reinterpret_cast<char*>(tag.data()), tag.size());
    ok = input.gcount() == static_cast<std::streamsize>(tag.size()) &&
        input.peek() == std::char_traits<char>::eof() &&
        EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_TAG, tag.size(), tag.data()) == 1;
  }
  int final_count = 0;
  if (ok) ok = EVP_DecryptFinal_ex(ctx.get(), out.data(), &final_count) == 1;
  if (ok && final_count) plaintext.write(reinterpret_cast<const char*>(out.data()), final_count);
  plaintext.flush();
  ok = ok && plaintext.good();
  plaintext.close();
  OPENSSL_cleanse(key.data(), key.size());
  if (!ok) { std::filesystem::remove(tar_path, ec); return false; }
  return true;
}

bool ExtractTar(const std::filesystem::path& tar_path, const std::filesystem::path& output_root,
                std::size_t expected_files, std::uint64_t expected_bytes) {
  struct archive* reader = archive_read_new();
  if (!reader) return false;
  archive_read_support_filter_none(reader);
  archive_read_support_format_tar(reader);
  bool ok = archive_read_open_filename(reader, tar_path.c_str(), 64 * 1024) == ARCHIVE_OK;

  std::set<std::string> seen;
  std::size_t actual_files = 0;
  std::uint64_t actual_bytes = 0;
  struct archive_entry* entry = nullptr;
  int archive_status = ARCHIVE_OK;
  while (ok && (archive_status = archive_read_next_header(reader, &entry)) == ARCHIVE_OK) {
    const char* raw_name = archive_entry_pathname(entry);
    if (!raw_name) { ok = false; break; }
    std::string member_name(raw_name);
    while (member_name.size() > 1 && member_name.back() == '/') member_name.pop_back();
    const std::filesystem::path member(member_name);
    const auto type = archive_entry_filetype(entry);
    const bool is_directory = type == AE_IFDIR;
    const bool is_regular = type == AE_IFREG;
    const auto entry_size = archive_entry_size(entry);
    if (!IsSafeArchiveEntry(member_name, is_directory, is_regular,
          archive_entry_symlink(entry) != nullptr, archive_entry_hardlink(entry) != nullptr) ||
        entry_size < 0 || (is_directory && entry_size != 0)) {
      ok = false; break;
    }
    if (is_regular) {
      const auto size = static_cast<std::uint64_t>(entry_size);
      if (actual_files >= expected_files || size > expected_bytes - actual_bytes) {
        ok = false; break;
      }
      ++actual_files;
      actual_bytes += size;
    }
    const auto normalized = member.lexically_normal().generic_string();
    if (!seen.insert(normalized).second) {
      ok = false; break;
    }
    const auto destination = output_root / member;
    std::error_code ec;
    if (type == AE_IFDIR) {
      std::filesystem::create_directories(destination, ec);
      if (ec || archive_read_data_skip(reader) != ARCHIVE_OK) { ok = false; break; }
    } else {
      std::filesystem::create_directories(destination.parent_path(), ec);
      if (ec) { ok = false; break; }
      std::ofstream output(destination, std::ios::binary | std::ios::trunc);
      if (!output) { ok = false; break; }
      std::array<char, kIoChunk> buffer{};
      std::uint64_t remaining = static_cast<std::uint64_t>(entry_size);
      while (remaining) {
        const auto wanted = static_cast<std::size_t>(
            std::min<std::uint64_t>(remaining, buffer.size()));
        const auto count = archive_read_data(reader, buffer.data(), wanted);
        if (count <= 0 || static_cast<std::size_t>(count) > wanted) {
          ok = false; break;
        }
        output.write(buffer.data(), count);
        if (!output.good()) { ok = false; break; }
        remaining -= static_cast<std::uint64_t>(count);
      }
      if (!ok || archive_read_data(reader, buffer.data(), 1) != 0 || !output.good()) {
        ok = false; break;
      }
    }
  }
  if (archive_status != ARCHIVE_EOF) {
    ok = false;
  }
  if (!seen.contains("state") || actual_files != expected_files ||
      actual_bytes != expected_bytes) ok = false;
  if (archive_read_close(reader) != ARCHIVE_OK) ok = false;
  if (archive_read_free(reader) != ARCHIVE_OK) ok = false;
  return ok;
}
} // namespace

bool IsSafeArchiveEntry(const std::string& pathname, bool is_directory,
                        bool is_regular_file, bool is_symlink, bool is_hardlink) {
  if (is_symlink || is_hardlink || (is_directory == is_regular_file)) return false;
  std::string member_name = pathname;
  while (member_name.size() > 1 && member_name.back() == '/') member_name.pop_back();
  const std::filesystem::path member(member_name);
  if (!SafeRelative(member) || member.begin()->string() != "state") return false;
  if (member == std::filesystem::path("state")) return is_directory;
  return true;
}

bool CreateAuthenticatedArchive(const std::filesystem::path& source_root,
    const std::filesystem::path& output_bundle, const std::filesystem::path& work_dir,
    const std::string& passphrase, const std::string& format_magic,
    SecureArchiveMetadata& metadata, std::string& error) {
  if (passphrase.size() < 12 || passphrase.size() > 4096 ||
      passphrase.find('\n') != std::string::npos || passphrase.find('\r') != std::string::npos) {
    error = "invalid_passphrase"; return false;
  }
  std::error_code ec;
  if (!std::filesystem::is_directory(source_root, ec) || ec) { error = "source_missing"; return false; }
  if (!DigestTree(source_root, metadata)) { error = "unsafe_or_unreadable_source"; return false; }
  const auto tar = work_dir / "authenticated-payload.tar";
  if (!WriteTar(source_root, tar)) { error = "archive_creation_failed"; return false; }
  std::filesystem::create_directories(output_bundle.parent_path().empty()
      ? std::filesystem::path(".") : output_bundle.parent_path(), ec);
  if (ec) { error = "bundle_parent_creation_failed"; return false; }
  if (!EncryptTar(tar, output_bundle, passphrase, format_magic, metadata)) {
    error = "encryption_or_atomic_write_failed"; return false;
  }
  return true;
}

bool VerifyAuthenticatedArchive(const std::filesystem::path& bundle,
    const std::filesystem::path& work_dir, const std::string& passphrase,
    const std::string& format_magic, SecureArchiveMetadata& metadata, std::string& error) {
  if (passphrase.size() < 12 || passphrase.size() > 4096 ||
      passphrase.find('\n') != std::string::npos || passphrase.find('\r') != std::string::npos) {
    error = "invalid_passphrase"; return false;
  }
  const auto tar = work_dir / "authenticated-decrypted.tar";
  if (!DecryptTar(bundle, tar, passphrase, format_magic, metadata)) {
    error = "authentication_failed"; return false;
  }
  const auto extracted = work_dir / "authenticated-extracted";
  std::error_code ec;
  std::filesystem::create_directories(extracted, ec);
  if (ec || !ExtractTar(tar, extracted, metadata.file_count, metadata.bytes)) {
    error = "unsafe_or_invalid_archive"; return false;
  }
  SecureArchiveMetadata actual;
  if (!DigestTree(extracted / "state", actual) ||
      actual.file_count != metadata.file_count || actual.bytes != metadata.bytes ||
      actual.checksum != metadata.checksum) {
    error = "authenticated_manifest_mismatch"; return false;
  }
  return true;
}
} // namespace sovereign::archive::detail
