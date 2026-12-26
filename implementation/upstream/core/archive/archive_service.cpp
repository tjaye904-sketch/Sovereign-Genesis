
#include "archive_service.hpp"
#include "secure_archive.hpp"
#include <chrono>
#include <cstdlib>
#include <cerrno>
#include <fstream>
#include <cctype>
#include <cstdlib>
#include <sstream>
#include <iomanip>
#include <system_error>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <unistd.h>
#endif
namespace sovereign::archive {
namespace {
std::string Hex(const std::array<std::uint8_t,16>& b){
  static constexpr char k[]="0123456789abcdef"; std::string o(32,'0');
  for(size_t i=0;i<16;++i){o[i*2]=k[(b[i]>>4)&0xF];o[i*2+1]=k[b[i]&0xF];} return o;}
bool Unhex(const std::string& h, std::array<std::uint8_t,16>& b){
  if(h.size()!=32)return false;
  auto n=[](char c){if(c>='0'&&c<='9')return c-'0';if(c>='a'&&c<='f')return c-'a'+10;if(c>='A'&&c<='F')return c-'A'+10;return -1;};
  for(size_t i=0;i<16;++i){int hi=n(h[i*2]),lo=n(h[i*2+1]);if(hi<0||lo<0)return false;b[i]=uint8_t((hi<<4)|lo);} return true;}
std::string Esc(const std::string& s){std::string o;for(char c:s){if(c=='|'||c=='\\'||c=='\n'){o.push_back('\\');o.push_back(c=='\n'?'n':c);}else o.push_back(c);}return o;}
std::string Unesc(const std::string& s){std::string o;for(size_t i=0;i<s.size();++i){if(s[i]=='\\'&&i+1<s.size()){++i;o.push_back(s[i]=='n'?'\n':s[i]);}else o.push_back(s[i]);}return o;}
}
ArchiveService::ArchiveService(common::SecureRandomBytesProvider random_bytes_provider)
    : random_bytes_provider_(random_bytes_provider)
{
}
Result<ArtifactId> ArchiveService::NewId() const
{
  Result<ArtifactId> result;
  if (!common::FillSecureRandomBytes(result.value.bytes, random_bytes_provider_))
    result.error = ArchiveError::EntropyUnavailable;
  return result;
}
std::uint64_t ArchiveService::Now(){using namespace std::chrono;return uint64_t(duration_cast<seconds>(system_clock::now().time_since_epoch()).count());}
ArchiveError ArchiveService::Open(const std::filesystem::path& d){std::lock_guard lock(mutex_);directory_=d;std::error_code ec;std::filesystem::create_directories(directory_,ec);if(ec)return ArchiveError::StorageFailure;open_=true;return Load();}
void ArchiveService::Close() noexcept{std::lock_guard lock(mutex_);if(open_)(void)Save();open_=false;}
ArchiveError ArchiveService::Load(){artifacts_.clear();std::ifstream in(directory_/"artifacts.dat");std::string line;while(std::getline(in,line)){if(line.empty())continue;std::vector<std::string> p;std::string cur;for(size_t i=0;i<line.size();++i){if(line[i]=='\\'&&i+1<line.size()){cur.push_back(line[i++]);cur.push_back(line[i]);}else if(line[i]=='|'){p.push_back(cur);cur.clear();}else cur.push_back(line[i]);}p.push_back(cur);if(p.size()<5)continue;Artifact a;if(!Unhex(p[0],a.id.bytes))continue;Unhex(p[1],a.author.bytes);a.content_hash=Unesc(p[2]);a.label=Unesc(p[3]);a.created_unix_seconds=std::stoull(p[4]);artifacts_.push_back(a);}return ArchiveError::Ok;}
ArchiveError ArchiveService::Save() const{std::ofstream out(directory_/"artifacts.dat",std::ios::trunc);if(!out)return ArchiveError::StorageFailure;for(const auto& a:artifacts_){out<<Hex(a.id.bytes)<<'|'<<Hex(a.author.bytes)<<'|'<<Esc(a.content_hash)<<'|'<<Esc(a.label)<<'|'<<a.created_unix_seconds<<'\n';}return ArchiveError::Ok;}
Result<ArtifactId> ArchiveService::Store(const Artifact& artifact){std::lock_guard lock(mutex_);Result<ArtifactId> r;if(!open_||artifact.content_hash.empty()){r.error=ArchiveError::InvalidArgument;return r;}Artifact a=artifact;bool nil=true;for(auto b:a.id.bytes)if(b){nil=false;break;}if(nil){auto generated_id=NewId();if(!generated_id.Ok()){r.error=generated_id.error;return r;}a.id=generated_id.value;}if(!a.created_unix_seconds)a.created_unix_seconds=Now();artifacts_.push_back(a);if(Save()!=ArchiveError::Ok){artifacts_.pop_back();r.error=ArchiveError::StorageFailure;return r;}r.value=a.id;return r;}
Result<Artifact> ArchiveService::Get(const ArtifactId& id) const{std::lock_guard lock(mutex_);Result<Artifact> r;for(const auto& a:artifacts_)if(a.id==id){r.value=a;return r;}r.error=ArchiveError::NotFound;return r;}
Result<std::vector<Artifact>> ArchiveService::List() const{std::lock_guard lock(mutex_);Result<std::vector<Artifact>> r;r.value=artifacts_;return r;}
} // namespace

namespace {
class PrivateTempDirectory {
public:
  PrivateTempDirectory() {
    std::error_code ec;
    const auto base = std::filesystem::temp_directory_path(ec);
    if (ec) return;
    for (unsigned attempt = 0; attempt < 32; ++attempt) {
      std::array<std::uint8_t, 16> random{};
      if (!sovereign::common::FillSecureRandomBytes(random)) return;
      std::ostringstream name;
      name << "sovereign-migration-" << std::hex << std::setfill('0');
      for (const auto byte : random)
        name << std::setw(2) << static_cast<unsigned>(byte);
      path_ = base / name.str();
#ifdef _WIN32
      if (std::filesystem::create_directory(path_, ec)) {
        std::filesystem::permissions(path_, std::filesystem::perms::owner_all,
            std::filesystem::perm_options::replace, ec);
        if (ec) {
          std::filesystem::remove_all(path_, ec);
          path_.clear();
        }
        return;
      }
#else
      if (::mkdir(path_.c_str(), S_IRWXU) == 0) return;
#endif
      ec.clear();
    }
    path_.clear();
  }
  ~PrivateTempDirectory() {
    if (!path_.empty()) {
      std::error_code ec;
      std::filesystem::remove_all(path_, ec);
    }
  }
  const std::filesystem::path& Path() const { return path_; }
  explicit operator bool() const { return !path_.empty(); }
private:
  std::filesystem::path path_;
};
}


namespace {
constexpr const char* kCoreSnapshotMagic = "SOVEREIGN_CORE_SNAPSHOT_V2";
bool AtomicOverlayRestore(const std::filesystem::path&, const std::filesystem::path&, std::string&);
bool RecoverRestoreTransactionInternal(const std::filesystem::path&, std::string&);
bool RecoverRestoreTransactionWithLock(const std::filesystem::path&, std::string&);

bool CopySnapshotTree(const std::filesystem::path& source,
                      const std::filesystem::path& destination) {
  std::error_code ec;
  const auto source_status = std::filesystem::symlink_status(source, ec);
  if (ec || !std::filesystem::is_directory(source_status) ||
      std::filesystem::is_symlink(source_status)) return false;
  std::filesystem::create_directories(destination, ec);
  if (ec) return false;
  for (std::filesystem::recursive_directory_iterator it(source), end; it != end; it.increment(ec)) {
    if (ec) return false;
    const auto status = it->symlink_status(ec);
    if (ec || std::filesystem::is_symlink(status)) return false;
    const auto relative = it->path().lexically_relative(source);
    const auto target = destination / relative;
    if (std::filesystem::is_directory(status)) {
      std::filesystem::create_directories(target, ec);
    } else if (std::filesystem::is_regular_file(status)) {
      std::filesystem::create_directories(target.parent_path(), ec);
      if (!ec) std::filesystem::copy_file(it->path(), target,
          std::filesystem::copy_options::overwrite_existing, ec);
    } else return false;
    if (ec) return false;
  }
  return true;
}
} // namespace

namespace sovereign::archive {
CoreBackupReport ArchiveService::CreateCoreSnapshot(
    const std::filesystem::path& data_root,
    const std::filesystem::path& snapshot_dir,
    const std::string& passphrase) {
  CoreBackupReport report;
  report.snapshot_dir = snapshot_dir;
  PrivateTempDirectory work;
  if (!work) { report.detail = "temporary_directory_failed"; return report; }
  const auto stage = work.Path() / "stage" / "state";
  if (!CopySnapshotTree(data_root, stage)) {
    report.detail = "snapshot_copy_failed_or_unsafe_source";
    return report;
  }
  detail::SecureArchiveMetadata metadata;
  std::string error;
  if (!detail::CreateAuthenticatedArchive(stage, snapshot_dir / "snapshot.sov",
      work.Path(), passphrase, kCoreSnapshotMagic, metadata, error)) {
    report.detail = error;
    return report;
  }
  report.file_count = metadata.file_count;
  report.total_bytes = metadata.bytes;
  report.checksum_hex = metadata.checksum;
  report.ok = true;
  report.detail = "snapshot_created_authenticated_v2";
  return report;
}

CoreBackupReport ArchiveService::VerifyCoreSnapshot(
    const std::filesystem::path& snapshot_dir, const std::string& passphrase) {
  CoreBackupReport report;
  report.snapshot_dir = snapshot_dir;
  PrivateTempDirectory work;
  if (!work) { report.detail = "temporary_directory_failed"; return report; }
  detail::SecureArchiveMetadata metadata;
  std::string error;
  if (!detail::VerifyAuthenticatedArchive(snapshot_dir / "snapshot.sov",
      work.Path(), passphrase, kCoreSnapshotMagic, metadata, error)) {
    report.detail = error;
    return report;
  }
  report.file_count = metadata.file_count;
  report.total_bytes = metadata.bytes;
  report.checksum_hex = metadata.checksum;
  report.ok = true;
  report.detail = "snapshot_verified_authenticated_v2";
  return report;
}

CoreBackupReport ArchiveService::RestoreCoreSnapshot(
    const std::filesystem::path& snapshot_dir,
    const std::filesystem::path& target_data_root,
    const std::string& passphrase) {
  CoreBackupReport report;
  report.snapshot_dir = snapshot_dir;
  PrivateTempDirectory work;
  if (!work) { report.detail = "temporary_directory_failed"; return report; }
  detail::SecureArchiveMetadata metadata;
  std::string error;
  if (!detail::VerifyAuthenticatedArchive(snapshot_dir / "snapshot.sov",
      work.Path(), passphrase, kCoreSnapshotMagic, metadata, error)) {
    report.detail = error;
    return report;
  }
  const auto state = work.Path() / "authenticated-extracted" / "state";
  std::string restore_detail;
  if (!AtomicOverlayRestore(state, target_data_root, restore_detail)) {
    report.detail = restore_detail.empty() ? "atomic_restore_failed" : restore_detail;
    return report;
  }
  report.file_count = metadata.file_count;
  report.total_bytes = metadata.bytes;
  report.checksum_hex = metadata.checksum;
  report.ok = true;
  report.detail = "snapshot_restored_authenticated_v2";
  return report;
}
} // namespace sovereign::archive

namespace sovereign::archive {
bool ArchiveService::RecoverInterruptedRestore(
    const std::filesystem::path& target_data_root, std::string& detail) {
#ifndef _WIN32
  return RecoverRestoreTransactionWithLock(target_data_root, detail);
#else
  const auto normalized = target_data_root.lexically_normal();
  const auto parent = normalized.parent_path().empty()
      ? std::filesystem::path(".") : normalized.parent_path();
  const auto journal = parent / ("." + normalized.filename().string() +
      ".sovereign-restore.journal");
  std::error_code ec;
  if (std::filesystem::exists(journal, ec) || ec) {
    detail = "interrupted_restore_recovery_requires_posix_host";
    return false;
  }
  detail = "no_interrupted_restore";
  return true;
#endif
}
} // namespace sovereign::archive

namespace {
std::string Lower(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(),
      [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return value;
}

bool SecretPathComponent(const std::filesystem::path& relative) {
  for (const auto& component : relative) {
    const auto name = Lower(component.string());
    if (name == "secrets" || name == "secret" || name == "keys" ||
        name == "key" || name == "keyring" || name == ".secrets" ||
        name == ".ssh" || name.rfind("private", 0) == 0) return true;
  }
  const auto extension = Lower(relative.extension().string());
  return extension == ".key" || extension == ".pem" || extension == ".p12" ||
      extension == ".pfx" || extension == ".keystore";
}

std::string DecodeField(const std::string& field) {
  std::string decoded;
  for (std::size_t i = 0; i < field.size(); ++i) {
    if (field[i] == '\\' && i + 1 < field.size()) {
      ++i;
      decoded.push_back(field[i] == 'n' ? '\n' : field[i]);
    } else decoded.push_back(field[i]);
  }
  return decoded;
}

std::vector<std::string> SplitEscapedFields(const std::string& line) {
  std::vector<std::string> fields;
  std::string field;
  for (std::size_t i = 0; i < line.size(); ++i) {
    if (line[i] == '\\' && i + 1 < line.size()) {
      field.push_back(line[i++]);
      field.push_back(line[i]);
    } else if (line[i] == '|') {
      fields.push_back(field);
      field.clear();
    } else field.push_back(line[i]);
  }
  fields.push_back(field);
  return fields;
}

std::string SlugForName(const std::string& value) {
  std::string slug;
  bool separator = false;
  for (unsigned char c : value) {
    if (std::isalnum(c)) {
      if (separator && !slug.empty()) slug.push_back('-');
      slug.push_back(static_cast<char>(std::tolower(c)));
      separator = false;
    } else separator = true;
  }
  return slug;
}

bool WorkspaceSelected(const std::string& name, const std::vector<std::string>& slugs) {
  const auto lower_name = Lower(name);
  const auto normalized_slug = SlugForName(name);
  for (const auto& slug : slugs) {
    if (Lower(slug) == lower_name || Lower(slug) == normalized_slug) return true;
  }
  return false;
}

bool CopyFilteredTree(const std::filesystem::path& source,
                      const std::filesystem::path& destination,
                      const std::vector<std::string>& workspace_slugs,
                      std::size_t& secrets_excluded) {
  std::error_code ec;
  const auto source_status = std::filesystem::symlink_status(source, ec);
  if (ec || !std::filesystem::is_directory(source_status) ||
      std::filesystem::is_symlink(source_status)) return false;
  std::filesystem::create_directories(destination, ec);
  if (ec) return false;
  for (std::filesystem::recursive_directory_iterator it(source, ec), end;
       it != end; it.increment(ec)) {
    if (ec) return false;
    const auto relative = it->path().lexically_relative(source);
    const auto status = it->symlink_status(ec);
    if (ec) return false;
    if (std::filesystem::is_symlink(status)) {
      ++secrets_excluded;
      if (it->is_directory(ec)) it.disable_recursion_pending();
      continue;
    }
    if (SecretPathComponent(relative)) {
      ++secrets_excluded;
      if (std::filesystem::is_directory(status)) it.disable_recursion_pending();
      continue;
    }
    if (!workspace_slugs.empty() && relative == std::filesystem::path("workspace/workspaces.dat")) {
      std::ifstream input(it->path());
      std::ofstream output(destination / relative, std::ios::trunc);
      if (!input || !output) return false;
      std::string line;
      while (std::getline(input, line)) {
        const auto fields = SplitEscapedFields(line);
        if (fields.size() >= 2 &&
            WorkspaceSelected(DecodeField(fields[1]), workspace_slugs)) output << line << '\n';
      }
      if (!output.good()) return false;
      continue;
    }
    const auto target = destination / relative;
    if (std::filesystem::is_directory(status)) {
      std::filesystem::create_directories(target, ec);
      if (ec) return false;
    } else if (std::filesystem::is_regular_file(status)) {
      std::filesystem::create_directories(target.parent_path(), ec);
      if (ec) return false;
      std::filesystem::copy_file(it->path(), target,
          std::filesystem::copy_options::overwrite_existing, ec);
      if (ec) return false;
    }
  }
  return !ec;
}


} // namespace

namespace {
constexpr const char* kMigrationMagicV2 = "SOVEREIGN_MIGRATION_BUNDLE_V2";

bool RestoreSuffix(std::string& suffix) {
  std::array<std::uint8_t, 16> random{};
  if (!sovereign::common::FillSecureRandomBytes(random)) return false;
  std::ostringstream out;
  out << std::hex << std::setfill('0');
  for (const auto byte : random)
    out << std::setw(2) << static_cast<unsigned>(byte);
  suffix = out.str();
  return true;
}

bool InspectRestoreDirectory(const std::filesystem::path& path, bool& exists) {
  std::error_code ec;
  const auto status = std::filesystem::symlink_status(path, ec);
  if (ec == std::errc::no_such_file_or_directory) {
    ec.clear();
    exists = false;
    return true;
  }
  if (ec || std::filesystem::is_symlink(status) ||
      (std::filesystem::exists(status) && !std::filesystem::is_directory(status)))
    return false;
  exists = std::filesystem::exists(status);
  return true;
}

#ifndef _WIN32
class RestoreLock {
public:
  explicit RestoreLock(const std::filesystem::path& target) {
    const auto path = target.parent_path() /
        ("." + target.filename().string() + ".sovereign-restore.lock");
    fd_ = ::open(path.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC,
        S_IRUSR | S_IWUSR);
    if (fd_ < 0) return;
    struct stat st{};
    if (::fstat(fd_, &st) != 0 || !S_ISREG(st.st_mode) ||
        st.st_uid != ::geteuid() || (st.st_mode & 0077) != 0 ||
        ::flock(fd_, LOCK_EX | LOCK_NB) != 0) {
      ::close(fd_);
      fd_ = -1;
    }
  }
  ~RestoreLock() {
    if (fd_ >= 0) {
      (void)::flock(fd_, LOCK_UN);
      ::close(fd_);
    }
  }
  explicit operator bool() const { return fd_ >= 0; }
  RestoreLock(const RestoreLock&) = delete;
  RestoreLock& operator=(const RestoreLock&) = delete;
private:
  int fd_{-1};
};

struct RestoreJournal {
  std::string stage;
  std::string backup;
  bool had_target{false};
  std::string phase;
};

std::filesystem::path RestoreJournalPath(const std::filesystem::path& target) {
  return target.parent_path() /
      ("." + target.filename().string() + ".sovereign-restore.journal");
}

void RestoreCrashPoint(const char* point) {
#ifdef SOVEREIGN_ENABLE_TEST_HOOKS
  const char* requested = std::getenv("SOVEREIGN_TEST_RESTORE_CRASH_AT");
  if (requested != nullptr && std::string(requested) == point)
    ::_exit(197);
#else
  (void)point;
#endif
}

bool WriteFdAll(int fd, const std::string& value) {
  std::size_t offset = 0;
  while (offset < value.size()) {
    const auto written = ::write(fd, value.data() + offset, value.size() - offset);
    if (written < 0 && errno == EINTR) continue;
    if (written <= 0) return false;
    offset += static_cast<std::size_t>(written);
  }
  return true;
}

bool SyncDirectory(const std::filesystem::path& directory) {
  const int fd = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0) return false;
  const bool ok = ::fsync(fd) == 0;
  ::close(fd);
  return ok;
}

bool SyncFile(const std::filesystem::path& file) {
  const int fd = ::open(file.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0) return false;
  const bool ok = ::fsync(fd) == 0;
  ::close(fd);
  return ok;
}

bool SyncTree(const std::filesystem::path& root) {
  std::error_code ec;
  const auto root_status = std::filesystem::symlink_status(root, ec);
  if (ec || !std::filesystem::is_directory(root_status) ||
      std::filesystem::is_symlink(root_status)) return false;
  std::vector<std::filesystem::path> directories{root};
  for (std::filesystem::recursive_directory_iterator it(root), end; it != end; it.increment(ec)) {
    if (ec) return false;
    const auto status = it->symlink_status(ec);
    if (ec || std::filesystem::is_symlink(status)) return false;
    if (std::filesystem::is_regular_file(status)) {
      if (!SyncFile(it->path())) return false;
    } else if (std::filesystem::is_directory(status)) {
      directories.push_back(it->path());
    } else return false;
  }
  std::sort(directories.begin(), directories.end(),
      [](const auto& a, const auto& b) {
        return std::distance(a.begin(), a.end()) > std::distance(b.begin(), b.end());
      });
  for (const auto& directory : directories) if (!SyncDirectory(directory)) return false;
  return true;
}

bool WriteJournalAtomic(const std::filesystem::path& journal,
                        const std::filesystem::path& parent,
                        const RestoreJournal& record) {
  const std::string contents = std::string("SOVEREIGN_RESTORE_TXN_V1\n") +
      "stage=" + record.stage + "\n" +
      "backup=" + record.backup + "\n" +
      "had_target=" + std::string(record.had_target ? "1" : "0") + "\n" +
      "phase=" + record.phase + "\n";
  std::string suffix;
  if (!RestoreSuffix(suffix)) return false;
  const auto temporary = journal.string() + ".tmp-" + suffix;
  const int fd = ::open(temporary.c_str(),
      O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, S_IRUSR | S_IWUSR);
  if (fd < 0) return false;
  bool ok = WriteFdAll(fd, contents) && ::fsync(fd) == 0;
  if (::close(fd) != 0) ok = false;
  if (ok) {
    std::error_code ec;
    std::filesystem::rename(temporary, journal, ec);
    ok = !ec && SyncDirectory(parent);
  }
  if (!ok) {
    std::error_code ec;
    std::filesystem::remove(temporary, ec);
  }
  return ok;
}

bool ReadJournal(const std::filesystem::path& path, RestoreJournal& record) {
  const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0) return false;
  struct stat st{};
  bool ok = ::fstat(fd, &st) == 0 && S_ISREG(st.st_mode) &&
      st.st_size > 0 && st.st_size <= 4096 && st.st_uid == ::geteuid() &&
      (st.st_mode & 0022) == 0;
  std::string contents;
  if (ok) {
    contents.resize(static_cast<std::size_t>(st.st_size));
    std::size_t offset = 0;
    while (offset < contents.size()) {
      const auto count = ::read(fd, contents.data() + offset, contents.size() - offset);
      if (count < 0 && errno == EINTR) continue;
      if (count <= 0) { ok = false; break; }
      offset += static_cast<std::size_t>(count);
    }
  }
  ::close(fd);
  if (!ok) return false;
  std::istringstream input(contents);
  std::string magic, stage, backup, had_target, phase, extra;
  if (!std::getline(input, magic) || !std::getline(input, stage) ||
      !std::getline(input, backup) || !std::getline(input, had_target) ||
      !std::getline(input, phase) || std::getline(input, extra)) return false;
  if (magic != "SOVEREIGN_RESTORE_TXN_V1" ||
      stage.rfind("stage=", 0) != 0 || backup.rfind("backup=", 0) != 0 ||
      had_target.rfind("had_target=", 0) != 0 || phase.rfind("phase=", 0) != 0)
    return false;
  record.stage = stage.substr(6);
  record.backup = backup.substr(7);
  const auto had = had_target.substr(11);
  record.phase = phase.substr(6);
  if (had != "0" && had != "1") return false;
  record.had_target = had == "1";
  return record.phase == "prepared" || record.phase == "old_moved" ||
      record.phase == "new_installed";
}

bool ValidGeneratedName(const std::string& value, const std::string& prefix) {
  if (value.rfind(prefix, 0) != 0 || value.size() <= prefix.size()) return false;
  if (std::filesystem::path(value).filename().string() != value) return false;
  for (unsigned char c : value.substr(prefix.size())) {
    if (!std::isalnum(c) && c != '-') return false;
  }
  return true;
}


bool RemoveRestoreDirectory(const std::filesystem::path& path) {
  bool exists = false;
  if (!InspectRestoreDirectory(path, exists)) return false;
  if (!exists) return true;
  std::error_code ec;
  std::filesystem::remove_all(path, ec);
  return !ec;
}

bool RemoveRestoreJournal(const std::filesystem::path& journal,
                          const std::filesystem::path& parent) {
  std::error_code ec;
  std::filesystem::remove(journal, ec);
  return !ec && SyncDirectory(parent);
}

bool RecoverRestoreTransactionInternal(const std::filesystem::path& target,
                                       std::string& detail) {
  const auto normalized = target.lexically_normal();
  if (normalized.empty() || normalized == normalized.root_path() ||
      normalized.filename().empty()) {
    detail = "invalid_restore_target";
    return false;
  }
  const auto parent = normalized.parent_path().empty()
      ? std::filesystem::path(".") : normalized.parent_path();
  const auto journal = RestoreJournalPath(normalized);
  std::error_code ec;
  const auto journal_status = std::filesystem::symlink_status(journal, ec);
  if (ec == std::errc::no_such_file_or_directory) {
    detail = "no_interrupted_restore";
    return true;
  }
  if (ec || std::filesystem::is_symlink(journal_status) ||
      !std::filesystem::is_regular_file(journal_status)) {
    detail = "restore_journal_unsafe";
    return false;
  }

  RestoreJournal record;
  if (!ReadJournal(journal, record)) {
    detail = "restore_journal_invalid";
    return false;
  }
  const auto target_name = normalized.filename().string();
  if (!ValidGeneratedName(record.stage, target_name + ".restore-") ||
      (record.had_target &&
       !ValidGeneratedName(record.backup, target_name + ".backup-")) ||
      (!record.had_target && record.backup != "-")) {
    detail = "restore_journal_paths_invalid";
    return false;
  }
  const auto stage = parent / record.stage;
  const auto backup = record.had_target ? parent / record.backup : std::filesystem::path{};
  bool target_exists = false, stage_exists = false, backup_exists = false;
  if (!InspectRestoreDirectory(normalized, target_exists) ||
      !InspectRestoreDirectory(stage, stage_exists) ||
      (record.had_target && !InspectRestoreDirectory(backup, backup_exists))) {
    detail = "restore_transaction_path_unsafe";
    return false;
  }

  auto finish = [&]() {
    if (!RemoveRestoreDirectory(stage)) return false;
    if (record.had_target && !RemoveRestoreDirectory(backup)) return false;
    return RemoveRestoreJournal(journal, parent);
  };
  auto rollback = [&]() {
    if (!record.had_target || !backup_exists) return false;
    if (target_exists && !RemoveRestoreDirectory(normalized)) return false;
    std::error_code rename_ec;
    std::filesystem::rename(backup, normalized, rename_ec);
    if (rename_ec || !SyncDirectory(parent)) return false;
    backup_exists = false;
    target_exists = true;
    return finish();
  };

  if (record.phase == "prepared") {
    if (record.had_target) {
      if (backup_exists) {
        if (target_exists) {
          detail = "restore_transaction_conflict";
          return false;
        }
        if (!rollback()) { detail = "restore_rollback_failed"; return false; }
      } else if (target_exists) {
        if (!finish()) { detail = "restore_cleanup_failed"; return false; }
      } else {
        detail = "restore_transaction_state_missing";
        return false;
      }
    } else {
      if (target_exists && stage_exists) {
        detail = "restore_transaction_conflict";
        return false;
      }
      if (!finish()) { detail = "restore_cleanup_failed"; return false; }
    }
    detail = "interrupted_restore_recovered";
    return true;
  }

  if (record.phase == "old_moved") {
    if (!rollback()) { detail = "restore_rollback_failed"; return false; }
    detail = "interrupted_restore_rolled_back";
    return true;
  }

  if (target_exists) {
    if (!finish()) { detail = "restore_finalize_failed"; return false; }
    detail = "interrupted_restore_finalized";
    return true;
  }
  if (record.had_target && backup_exists && rollback()) {
    detail = "interrupted_restore_rolled_back";
    return true;
  }
  detail = "restore_transaction_state_missing";
  return false;
}

bool RecoverRestoreTransactionWithLock(const std::filesystem::path& target,
                                       std::string& detail) {
  const auto normalized = target.lexically_normal();
  const auto parent = normalized.parent_path().empty()
      ? std::filesystem::path(".") : normalized.parent_path();
  std::error_code ec;
  if (!std::filesystem::exists(parent, ec)) {
    detail = ec ? "restore_parent_unavailable" : "no_interrupted_restore";
    return !ec;
  }
  RestoreLock lock(normalized);
  if (!lock) {
    detail = "restore_transaction_busy_or_lock_unsafe";
    return false;
  }
  return RecoverRestoreTransactionInternal(normalized, detail);
}
#endif

bool AtomicOverlayRestore(const std::filesystem::path& source,
                          const std::filesystem::path& target,
                          std::string& detail) {
  detail = "restore_transaction_failed";
  std::error_code ec;
  const auto normalized = target.lexically_normal();
  if (normalized.empty() || normalized == normalized.root_path() ||
      normalized.filename().empty()) return false;
  const auto parent = normalized.parent_path().empty()
      ? std::filesystem::path(".") : normalized.parent_path();
  std::filesystem::create_directories(parent, ec);
  if (ec) return false;
#ifndef _WIN32
  RestoreLock restore_lock(normalized);
  if (!restore_lock) {
    detail = "restore_transaction_busy_or_lock_unsafe";
    return false;
  }
  std::string recovery_detail;
  if (!RecoverRestoreTransactionInternal(normalized, recovery_detail)) {
    detail = recovery_detail;
    return false;
  }
#endif
  const auto target_status = std::filesystem::symlink_status(normalized, ec);
  if (!ec && std::filesystem::is_symlink(target_status)) return false;
  ec.clear();

  std::filesystem::path stage, backup;
  for (unsigned i = 0; i < 32; ++i) {
    std::string suffix;
    if (!RestoreSuffix(suffix)) return false;
    stage = parent / (normalized.filename().string() + ".restore-" + suffix);
    backup = parent / (normalized.filename().string() + ".backup-" + suffix);
    if (!std::filesystem::exists(stage, ec) && !std::filesystem::exists(backup, ec)) {
#ifndef _WIN32
      if (::mkdir(stage.c_str(), S_IRWXU) == 0) break;
#else
      if (std::filesystem::create_directory(stage, ec)) break;
#endif
    }
    ec.clear();
    stage.clear();
  }
  if (stage.empty() || ec) return false;
  std::filesystem::permissions(stage, std::filesystem::perms::owner_all,
      std::filesystem::perm_options::replace, ec);
  if (ec) { std::filesystem::remove_all(stage, ec); return false; }

  auto copy_contents = [&](const std::filesystem::path& from,
                           const std::filesystem::path& to,
                           bool overlay) -> bool {
    std::error_code copy_ec;
    for (std::filesystem::directory_iterator it(from, copy_ec), end;
         !copy_ec && it != end; it.increment(copy_ec)) {
      const auto status = it->symlink_status(copy_ec);
      if (copy_ec || std::filesystem::is_symlink(status)) return false;
      const auto dest = to / it->path().filename();
      if (overlay) {
        std::filesystem::remove_all(dest, copy_ec);
        if (copy_ec) return false;
      }
      if (std::filesystem::is_directory(status)) {
        std::filesystem::copy(it->path(), dest,
            std::filesystem::copy_options::recursive, copy_ec);
      } else if (std::filesystem::is_regular_file(status)) {
        std::filesystem::copy_file(it->path(), dest,
            std::filesystem::copy_options::overwrite_existing, copy_ec);
      } else return false;
      if (copy_ec) return false;
    }
    return !copy_ec;
  };

  bool had_target = false;
  if (!InspectRestoreDirectory(normalized, had_target)) {
    std::filesystem::remove_all(stage, ec); return false;
  }
  if (had_target) {
    bool contains_link = false;
    for (std::filesystem::recursive_directory_iterator it(normalized, ec), end;
         !ec && it != end; it.increment(ec)) {
      if (std::filesystem::is_symlink(it->symlink_status(ec))) {
        contains_link = true;
        break;
      }
    }
    if (ec || contains_link) {
      std::filesystem::remove_all(stage, ec); return false;
    }
#ifndef _WIN32
    if (!SyncTree(normalized)) {
      std::filesystem::remove_all(stage, ec); return false;
    }
#endif
    if (!copy_contents(normalized, stage, false)) {
      std::filesystem::remove_all(stage, ec); return false;
    }
  }
  if (!copy_contents(source, stage, true)) {
    std::filesystem::remove_all(stage, ec); return false;
  }
#ifndef _WIN32
  if (!SyncTree(stage)) {
    std::filesystem::remove_all(stage, ec); return false;
  }
  RestoreJournal record;
  record.stage = stage.filename().string();
  record.backup = had_target ? backup.filename().string() : "-";
  record.had_target = had_target;
  record.phase = "prepared";
  const auto journal = RestoreJournalPath(normalized);
  if (!WriteJournalAtomic(journal, parent, record)) {
    std::filesystem::remove_all(stage, ec);
    return false;
  }
  RestoreCrashPoint("prepared");
  if (had_target) {
    std::filesystem::rename(normalized, backup, ec);
    if (ec || !SyncDirectory(parent)) {
      std::string ignored;
      (void)RecoverRestoreTransactionInternal(normalized, ignored);
      return false;
    }
    RestoreCrashPoint("target_moved");
    record.phase = "old_moved";
    if (!WriteJournalAtomic(journal, parent, record)) {
      std::string ignored;
      (void)RecoverRestoreTransactionInternal(normalized, ignored);
      return false;
    }
    RestoreCrashPoint("old_moved");
  }
  std::filesystem::rename(stage, normalized, ec);
  if (ec || !SyncDirectory(parent)) {
    std::string ignored;
    (void)RecoverRestoreTransactionInternal(normalized, ignored);
    return false;
  }
  RestoreCrashPoint("stage_installed");
  record.phase = "new_installed";
  if (!WriteJournalAtomic(journal, parent, record)) {
    std::string ignored;
    (void)RecoverRestoreTransactionInternal(normalized, ignored);
    return false;
  }
  RestoreCrashPoint("new_installed");
  if (had_target && !RemoveRestoreDirectory(backup)) return false;
  if (had_target && !SyncDirectory(parent)) return false;
  RestoreCrashPoint("backup_removed");
  if (!RemoveRestoreJournal(journal, parent)) return false;
  RestoreCrashPoint("journal_removed");
  detail = "restore_committed";
  return true;
#else
  if (had_target) {
    std::filesystem::rename(normalized, backup, ec);
    if (ec) { std::filesystem::remove_all(stage, ec); return false; }
  }
  std::filesystem::rename(stage, normalized, ec);
  if (ec) {
    if (had_target) {
      std::error_code rollback_ec;
      std::filesystem::rename(backup, normalized, rollback_ec);
    }
    std::filesystem::remove_all(stage, ec);
    return false;
  }
  if (had_target) std::filesystem::remove_all(backup, ec);
  detail = "restore_committed";
  return true;
#endif
}

} // namespace

namespace sovereign::archive {
MigrationBundleReport ArchiveService::CreateMigrationBundle(
    const std::filesystem::path& data_root,
    const std::filesystem::path& output_bundle,
    const std::string& passphrase,
    const std::vector<std::string>& workspace_slugs) {
  MigrationBundleReport report;
  report.bundle_path = output_bundle;
  if (passphrase.empty() || passphrase.find('\n') != std::string::npos ||
      passphrase.find('\r') != std::string::npos) {
    report.detail = "invalid_passphrase";
    return report;
  }
  std::error_code ec;
  if (!std::filesystem::is_directory(data_root, ec) || ec) {
    report.detail = "data_root_missing";
    return report;
  }
  PrivateTempDirectory work;
  if (!work) { report.detail = "temporary_directory_failed"; return report; }
  const auto stage = work.Path() / "stage";
  if (!CopyFilteredTree(data_root, stage / "state", workspace_slugs, report.secrets_excluded)) {
    report.detail = "snapshot_copy_failed";
    return report;
  }
  detail::SecureArchiveMetadata metadata;
  metadata.secrets_excluded = report.secrets_excluded;
  std::string error;
  if (!detail::CreateAuthenticatedArchive(stage / "state", output_bundle, work.Path(),
      passphrase, kMigrationMagicV2, metadata, error)) {
    report.detail = error;
    return report;
  }
  report.manifest_checksum = metadata.checksum;
  report.file_count = metadata.file_count;
  report.bytes = metadata.bytes;
  report.ok = true;
  report.detail = "bundle_created_authenticated_v2";
  return report;
}

MigrationBundleReport ArchiveService::VerifyMigrationBundle(
    const std::filesystem::path& bundle, const std::string& passphrase) {
  MigrationBundleReport report;
  report.bundle_path = bundle;
  PrivateTempDirectory work;
  if (!work) { report.detail = "temporary_directory_failed"; return report; }
  detail::SecureArchiveMetadata metadata;
  std::string error;
  if (!detail::VerifyAuthenticatedArchive(bundle, work.Path(), passphrase,
      kMigrationMagicV2, metadata, error)) {
    report.detail = error;
    return report;
  }
  const auto state = work.Path() / "authenticated-extracted" / "state";
  std::error_code ec;
  for (std::filesystem::recursive_directory_iterator it(state, ec), end;
       !ec && it != end; it.increment(ec)) {
    const auto relative = it->path().lexically_relative(state);
    if (SecretPathComponent(relative) || it->is_symlink(ec)) {
      report.detail = "unsafe_archive_content";
      return report;
    }
  }
  if (ec) { report.detail = "archive_extraction_failed"; return report; }
  report.manifest_checksum = metadata.checksum;
  report.file_count = metadata.file_count;
  report.bytes = metadata.bytes;
  report.secrets_excluded = metadata.secrets_excluded;
  report.ok = true;
  report.detail = "bundle_verified_authenticated_v2";
  return report;
}

MigrationBundleReport ArchiveService::RestoreMigrationBundle(
    const std::filesystem::path& bundle,
    const std::string& passphrase,
    const std::filesystem::path& target_data_root) {
  MigrationBundleReport report;
  report.bundle_path = bundle;
  PrivateTempDirectory work;
  if (!work) { report.detail = "temporary_directory_failed"; return report; }
  detail::SecureArchiveMetadata metadata;
  std::string error;
  if (!detail::VerifyAuthenticatedArchive(bundle, work.Path(), passphrase,
      kMigrationMagicV2, metadata, error)) {
    report.detail = error;
    return report;
  }
  const auto state = work.Path() / "authenticated-extracted" / "state";
  std::error_code ec;
  for (std::filesystem::recursive_directory_iterator it(state, ec), end;
       !ec && it != end; it.increment(ec)) {
    if (SecretPathComponent(it->path().lexically_relative(state)) || it->is_symlink(ec)) {
      report.detail = "unsafe_archive_content";
      return report;
    }
  }
  if (ec) { report.detail = "archive_extraction_failed"; return report; }
  std::string restore_detail;
  if (!AtomicOverlayRestore(state, target_data_root, restore_detail)) {
    report.detail = restore_detail.empty() ? "atomic_restore_failed" : restore_detail;
    return report;
  }
  report.manifest_checksum = metadata.checksum;
  report.file_count = metadata.file_count;
  report.bytes = metadata.bytes;
  report.secrets_excluded = metadata.secrets_excluded;
  report.ok = true;
  report.detail = "bundle_restored_authenticated_v2";
  return report;
}
} // namespace sovereign::archive
