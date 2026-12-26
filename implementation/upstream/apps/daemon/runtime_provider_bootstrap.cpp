#include "runtime_provider_bootstrap.hpp"

#include "../../core/workspace_runtime/hybrid_runtime_supervisor.hpp"
#include "../../core/workspace_runtime/provider_persistence.hpp"
#include "../../core/workspace_runtime/provider_signing_key_store.hpp"

#include <array>
#include <cstdlib>
#include <cerrno>
#include <fcntl.h>
#include <charconv>
#include <utility>
#include <fstream>
#include <memory>
#include <sstream>
#include <system_error>
#include <sys/stat.h>
#include <unistd.h>

namespace sovereign::daemon
{
namespace
{
using namespace sovereign::workspace_runtime;

RuntimeProviderBootstrapResult Failure(ProviderBootstrapState state, std::string detail)
{
    return RuntimeProviderBootstrapResult{false, state, std::move(detail), 0};
}

bool ExistingRegularNonSymlink(const std::filesystem::path& path)
{
    if (path.empty() || !path.is_absolute())
        return false;
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(path, ec);
    return !ec && std::filesystem::is_regular_file(status) &&
        !std::filesystem::is_symlink(status);
}

bool PrivateDirectory(const std::filesystem::path& path)
{
    if (path.empty() || !path.is_absolute())
        return false;
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(path, ec);
    if (ec || !std::filesystem::is_directory(status) || std::filesystem::is_symlink(status))
        return false;
    const auto permissions = status.permissions();
    constexpr auto forbidden = std::filesystem::perms::group_all |
        std::filesystem::perms::others_all;
    return (permissions & forbidden) == std::filesystem::perms::none &&
        (permissions & std::filesystem::perms::owner_all) == std::filesystem::perms::owner_all;
}

bool PrivateDatabaseFile(const std::filesystem::path& path)
{
    if (!ExistingRegularNonSymlink(path))
        return false;
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(path, ec);
    if (ec)
        return false;
    const auto permissions = status.permissions();
    constexpr auto forbidden = std::filesystem::perms::group_all |
        std::filesystem::perms::others_all;
    constexpr auto required = std::filesystem::perms::owner_read |
        std::filesystem::perms::owner_write;
    return (permissions & forbidden) == std::filesystem::perms::none &&
        (permissions & required) == required;
}

bool ParsePositive(const std::string& value, std::uint32_t& result)
{
    if (value.empty())
        return false;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    return parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size() && result > 0;
}

bool LoadCatalog(const std::filesystem::path& path, HybridRuntimeSupervisorConfig& config,
    std::string& error)
{
    if (!ExistingRegularNonSymlink(path))
    {
        error = "workspace_catalog_missing_or_not_regular_non_symlink";
        return false;
    }
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || size == 0 || size > 1024 * 1024)
    {
        error = "workspace_catalog_size_invalid";
        return false;
    }
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
    {
        error = "workspace_catalog_open_failed";
        return false;
    }
    struct stat file_stat {};
    if (::fstat(fd, &file_stat) != 0 || !S_ISREG(file_stat.st_mode) ||
        (file_stat.st_mode & (S_IWGRP | S_IWOTH)) != 0 ||
        file_stat.st_size <= 0 || file_stat.st_size > 1024 * 1024)
    {
        ::close(fd);
        error = "workspace_catalog_file_type_or_size_invalid";
        return false;
    }
    std::string contents;
    contents.resize(static_cast<std::size_t>(file_stat.st_size));
    std::size_t offset = 0;
    while (offset < contents.size())
    {
        const auto count = ::read(fd, contents.data() + offset, contents.size() - offset);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
        {
            ::close(fd);
            error = "workspace_catalog_read_error";
            return false;
        }
        offset += static_cast<std::size_t>(count);
    }
    ::close(fd);
    std::istringstream input(contents);

    std::string line;
    std::size_t line_number = 0;
    while (std::getline(input, line))
    {
        ++line_number;
        if (line.empty() || line.front() == '#')
            continue;
        std::array<std::string, 8> fields;
        std::size_t start = 0;
        bool malformed_columns = false;
        for (std::size_t field = 0; field < fields.size(); ++field)
        {
            const auto tab = line.find('\t', start);
            if (field + 1 == fields.size())
            {
                if (tab != std::string::npos)
                    malformed_columns = true;
                fields[field] = line.substr(start);
            }
            else
            {
                if (tab == std::string::npos)
                {
                    malformed_columns = true;
                    break;
                }
                fields[field] = line.substr(start, tab - start);
                start = tab + 1;
            }
        }
        if (malformed_columns)
        {
            error = "workspace_catalog_column_count_invalid:" + std::to_string(line_number);
            return false;
        }

        WorkspaceBackendDefinition definition;
        definition.workspace_slug = fields[0];
        definition.image_digest = fields[2];
        definition.container_image_reference = fields[3];
        std::uint32_t cpu = 0, memory = 0, processes = 0, storage_gib = 0;
        if (!ParsePositive(fields[4], cpu) || cpu > 65535 ||
            !ParsePositive(fields[5], memory) ||
            !ParsePositive(fields[6], processes) || processes > 65535 ||
            !ParsePositive(fields[7], storage_gib) || storage_gib > 4096)
        {
            error = "workspace_catalog_resource_limit_invalid:" + std::to_string(line_number);
            return false;
        }
        definition.cpu_limit = static_cast<std::uint16_t>(cpu);
        definition.memory_limit_mb = memory;
        definition.process_limit = static_cast<std::uint16_t>(processes);
        definition.storage_limit_gib = storage_gib;
        if (fields[1] == "vm")
        {
            // VM rows intentionally reach the qualification gate as VM entries,
            // where they are rejected until guest process-limit attestation exists.
            definition.vm_base_image = "/catalog/vm-entry-blocked-pending-attestation";
        }
        else if (fields[1] != "container" && fields[1] != "sandbox")
        {
            error = "workspace_catalog_substrate_invalid:" + std::to_string(line_number);
            return false;
        }
        if (!config.workspaces.emplace(definition.workspace_slug, std::move(definition)).second)
        {
            error = "workspace_catalog_duplicate_slug:" + std::to_string(line_number);
            return false;
        }
    }
    if (config.workspaces.empty())
    {
        error = "workspace_catalog_empty";
        return false;
    }
    return true;
}

ProviderDescriptor ExpectedDescriptor()
{
    // Keep startup qualification pinned to the exact descriptor advertised by
    // the provider implementation; a duplicate hand-maintained list drifted.
    return HybridRuntimeProviderDescriptor();
}
} // namespace

bool ReloadRuntimeProviderCatalog(
    const std::filesystem::path& catalog_path,
    HybridRuntimeSupervisorConfig& config,
    std::string& error)
{
    auto candidate = config;
    candidate.workspaces.clear();
    if (!LoadCatalog(catalog_path, candidate, error))
        return false;
    config = std::move(candidate);
    return true;
}

bool InitializeRuntimeProviderState(
    const std::filesystem::path& data_root,
    std::string& error)
{
    error.clear();
    if (data_root.empty() || !data_root.is_absolute())
    {
        error = "absolute_data_root_required";
        return false;
    }
    struct stat parent_status {};
    if (::lstat(data_root.c_str(), &parent_status) != 0 ||
        !S_ISDIR(parent_status.st_mode) || S_ISLNK(parent_status.st_mode) ||
        (parent_status.st_mode & (S_IWGRP | S_IWOTH)) != 0)
    {
        error = "private_data_root_directory_required";
        return false;
    }

    const auto state_root = data_root / "runtime-provider";
    struct stat state_status {};
    if (::lstat(state_root.c_str(), &state_status) != 0)
    {
        if (errno != ENOENT || ::mkdir(state_root.c_str(), 0700) != 0)
        {
            error = "runtime_provider_state_directory_create_failed";
            return false;
        }
    }
    if (!PrivateDirectory(state_root))
    {
        error = "private_runtime_provider_directory_required";
        return false;
    }

    const auto trust_path = state_root / "trust.sqlite";
    const auto replay_path = state_root / "replay.sqlite";
    const auto validate_existing_or_missing = [&](const std::filesystem::path& path) {
        struct stat status {};
        if (::lstat(path.c_str(), &status) == 0)
            return S_ISREG(status.st_mode) && !S_ISLNK(status.st_mode) &&
                (status.st_mode & 0077) == 0 && (status.st_mode & 0600) == 0600;
        return errno == ENOENT;
    };
    if (!validate_existing_or_missing(trust_path) ||
        !validate_existing_or_missing(replay_path))
    {
        error = "existing_provider_database_not_private_regular_file";
        return false;
    }

    const mode_t previous_mask = ::umask(0077);
    bool stores_ready = false;
    {
        SqliteProviderTrustStore trust(trust_path.string());
        SqliteProviderReceiptReplayGuard replay(replay_path.string());
        stores_ready = trust.Ready() && trust.Durable() && replay.Ready() && replay.Durable();
    }
    ::umask(previous_mask);
    if (!stores_ready || !PrivateDatabaseFile(trust_path) || !PrivateDatabaseFile(replay_path))
    {
        error = "private_durable_provider_state_initialization_failed";
        return false;
    }
    return true;
}

std::optional<RuntimeProviderActivationResources> LoadRuntimeProviderActivationResources(
    const std::filesystem::path& data_root,
    const std::filesystem::path& catalog_path,
    std::string& error)
{
    error.clear();
    if (data_root.empty() || !data_root.is_absolute())
    {
        error = "absolute_data_root_required";
        return std::nullopt;
    }
    const auto state_root = data_root / "runtime-provider";
    const auto trust_path = state_root / "trust.sqlite";
    const auto replay_path = state_root / "replay.sqlite";
    if (!PrivateDirectory(state_root) || !PrivateDatabaseFile(trust_path))
    {
        error = "private_durable_provider_trust_store_required";
        return std::nullopt;
    }
    if (!PrivateDatabaseFile(replay_path))
    {
        error = "private_durable_provider_replay_store_required";
        return std::nullopt;
    }

    RuntimeProviderActivationResources resources;
    resources.backend_config.data_root = state_root;
    const char* require_mounts = std::getenv("SOVEREIGN_REQUIRE_WORKSPACE_DATA_MOUNTS");
    resources.backend_config.require_workspace_data_mounts =
        require_mounts != nullptr && std::string(require_mounts) == "1";
    resources.catalog_path = catalog_path;
    if (!LoadCatalog(catalog_path, resources.backend_config, error))
        return std::nullopt;
    resources.trust_store = std::make_shared<SqliteProviderTrustStore>(trust_path.string());
    if (!resources.trust_store->Ready() || !resources.trust_store->Durable())
    {
        error = "provider_trust_store_open_or_durability_failed";
        return std::nullopt;
    }
    resources.replay_guard =
        std::make_shared<SqliteProviderReceiptReplayGuard>(replay_path.string());
    if (!resources.replay_guard->Ready() || !resources.replay_guard->Durable())
    {
        error = "provider_replay_store_open_or_durability_failed";
        return std::nullopt;
    }
    return resources;
}

RuntimeProviderBootstrapResult QualifyRuntimeProviderAtStartup(
    const std::filesystem::path& data_root,
    const std::filesystem::path& credential_path,
    const std::filesystem::path& catalog_path)
{
    if (data_root.empty() || !data_root.is_absolute())
        return Failure(ProviderBootstrapState::TrustStoreNotDurable, "absolute_data_root_required");

    const auto state_root = data_root / "runtime-provider";
    const auto trust_path = state_root / "trust.sqlite";
    const auto replay_path = state_root / "replay.sqlite";
    if (!PrivateDirectory(state_root))
        return Failure(ProviderBootstrapState::TrustStoreNotDurable,
            "private_runtime_provider_directory_required:" + state_root.string());
    if (!PrivateDatabaseFile(trust_path))
        return Failure(ProviderBootstrapState::TrustStoreNotDurable,
            "existing_private_owner_managed_trust_database_required:" + trust_path.string());
    if (!PrivateDatabaseFile(replay_path))
        return Failure(ProviderBootstrapState::ReplayGuardNotDurable,
            "existing_private_durable_replay_database_required:" + replay_path.string());
    HybridRuntimeSupervisorConfig backend_config;
    backend_config.data_root = state_root;
    std::string catalog_error;
    if (!LoadCatalog(catalog_path, backend_config, catalog_error))
        return Failure(ProviderBootstrapState::WorkspaceCatalogInvalid, std::move(catalog_error));

    if (!ExistingRegularNonSymlink(credential_path))
        return Failure(ProviderBootstrapState::CredentialProviderMismatch,
            "systemd_transient_provider_credential_missing_or_unsafe");

    std::string key_error;
    auto key_material = SystemdCredentialProviderKeyStore::Load(credential_path, key_error);
    if (!key_material)
        return Failure(ProviderBootstrapState::CredentialProviderMismatch,
            "provider_credential_load_failed:" + key_error);

    auto trust_store = std::make_shared<SqliteProviderTrustStore>(trust_path.string());
    if (!trust_store->Ready())
        return Failure(ProviderBootstrapState::TrustStoreNotDurable, "trust_database_open_failed");
    auto replay_guard = std::make_shared<SqliteProviderReceiptReplayGuard>(replay_path.string());
    if (!replay_guard->Ready())
        return Failure(ProviderBootstrapState::ReplayGuardNotDurable, "replay_database_open_failed");

    const auto report = HybridRuntimeProviderBootstrapGate::Evaluate(
        *key_material, ExpectedDescriptor(), *trust_store, *replay_guard, backend_config);
    if (report.state == ProviderBootstrapState::ProviderKeyNotEnrolled ||
        report.state == ProviderBootstrapState::ProviderDescriptorNotPinned)
    {
        return RuntimeProviderBootstrapResult{
            true, ProviderBootstrapState::OwnerEnrollmentRequired,
            "provider_control_plane_ready_owner_enrollment_required:" + report.detail,
            backend_config.workspaces.size()};
    }
    return RuntimeProviderBootstrapResult{
        report.Ready(), report.state, report.detail, backend_config.workspaces.size()};
}

} // namespace sovereign::daemon
