#include "hybrid_runtime_supervisor.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <system_error>
#include <utility>

#include <openssl/crypto.h>
#include <openssl/evp.h>

namespace sovereign::workspace_runtime
{
namespace
{

std::string InstanceName(const ProviderRequestContext& context)
{
    const auto generation = context.instance_generation == 0 ? 1 : context.instance_generation;
    return "sov-" + context.workspace_slug + "-g" + std::to_string(generation);
}

std::string XmlEscape(const std::string& value)
{
    std::string output;
    output.reserve(value.size());
    for (const char c : value)
    {
        switch (c)
        {
            case '&': output += "&amp;"; break;
            case '<': output += "&lt;"; break;
            case '>': output += "&gt;"; break;
            case '\"': output += "&quot;"; break;
            case '\'': output += "&apos;"; break;
            default: output.push_back(c); break;
        }
    }
    return output;
}

bool Sha256File(const std::filesystem::path& path, std::string& digest)
{
    std::ifstream input(path, std::ios::binary);
    if (!input)
        return false;
    EVP_MD_CTX* context = EVP_MD_CTX_new();
    if (context == nullptr)
        return false;
    bool ok = EVP_DigestInit_ex(context, EVP_sha256(), nullptr) == 1;
    char buffer[64 * 1024];
    while (ok && input)
    {
        input.read(buffer, sizeof(buffer));
        const auto count = input.gcount();
        if (count > 0)
            ok = EVP_DigestUpdate(context, buffer, static_cast<std::size_t>(count)) == 1;
    }
    unsigned char hash[EVP_MAX_MD_SIZE]{};
    unsigned int hash_size = 0;
    if (ok)
        ok = EVP_DigestFinal_ex(context, hash, &hash_size) == 1 && hash_size == 32;
    EVP_MD_CTX_free(context);
    if (!ok)
        return false;
    std::ostringstream encoded;
    encoded << "sha256:" << std::hex << std::setfill('0');
    for (unsigned int i = 0; i < hash_size; ++i)
        encoded << std::setw(2) << static_cast<unsigned int>(hash[i]);
    digest = encoded.str();
    return true;
}

bool IsSafeInstanceId(const ProviderRequestContext& context)
{
    return context.runtime_instance_id == InstanceName(context);
}

std::string PodmanCgroupParent()
{
    std::string configured_path;
    const char* configured = std::getenv("SOVEREIGN_PODMAN_CGROUP_PARENT");
    if (configured != nullptr && *configured != '\0')
        configured_path = configured;
    else
    {
        std::ifstream cgroup_file("/proc/self/cgroup");
        std::string line;
        std::string process_cgroup;
        while (std::getline(cgroup_file, line))
        {
            if (line.rfind("0::", 0) == 0)
            {
                process_cgroup = line.substr(3);
                break;
            }
        }
        const std::filesystem::path process_path(process_cgroup);
        if (!process_path.is_absolute() || process_path.filename() != "sovereign")
            return {};
        const auto service_path = process_path.parent_path();
        if (service_path.empty() || service_path == service_path.root_path())
            return {};
        const auto service_directory = std::filesystem::path("/sys/fs/cgroup") / service_path.relative_path();
        std::ifstream service_processes(service_directory / "cgroup.procs");
        std::string process_id;
        if (!service_processes || std::getline(service_processes, process_id))
            return {};
        std::ifstream controllers_file(service_directory / "cgroup.controllers");
        std::string available;
        if (!controllers_file || !std::getline(controllers_file, available))
            return {};
        std::ifstream subtree_file(service_directory / "cgroup.subtree_control");
        std::string enabled;
        if (!subtree_file)
            return {};
        std::getline(subtree_file, enabled);
        const auto has_controller = [](const std::string& list, const std::string& wanted)
        {
            std::istringstream tokens(list);
            std::string token;
            while (tokens >> token)
                if (token == wanted)
                    return true;
            return false;
        };
        std::string to_enable;
        for (const auto* controller : {"cpu", "memory", "pids"})
        {
            if (!has_controller(available, controller))
                return {};
            if (!has_controller(enabled, controller))
            {
                if (!to_enable.empty())
                    to_enable.push_back(' ');
                to_enable.push_back('+');
                to_enable += controller;
            }
        }
        if (!to_enable.empty())
        {
            std::ofstream subtree_writer(service_directory / "cgroup.subtree_control");
            if (!subtree_writer)
                return {};
            subtree_writer << to_enable;
            subtree_writer.flush();
            if (!subtree_writer)
                return {};
        }
        std::ifstream verify_file(service_directory / "cgroup.subtree_control");
        if (!verify_file || !std::getline(verify_file, enabled))
            return {};
        for (const auto* controller : {"cpu", "memory", "pids"})
            if (!has_controller(enabled, controller))
                return {};
        configured_path = (service_path / "sovereign-workspaces").string();
    }
    const std::filesystem::path path(configured_path);
    if (!path.is_absolute() || path == path.root_path() ||
        path.lexically_normal() != path || path.filename() != "sovereign-workspaces" ||
        path.string().find('|') != std::string::npos ||
        path.string().find('\n') != std::string::npos ||
        path.string().find('\r') != std::string::npos)
        return {};
    return path.string();
}

std::string Sha256Text(const std::string& value)
{
    unsigned char hash[EVP_MAX_MD_SIZE]{};
    unsigned int size = 0;
    if (EVP_Digest(value.data(), value.size(), hash, &size, EVP_sha256(), nullptr) != 1 || size != 32)
        return {};
    static constexpr char hex[] = "0123456789abcdef";
    std::string result = "sha256:";
    for (unsigned int i = 0; i < size; ++i)
    {
        result.push_back(hex[hash[i] >> 4]);
        result.push_back(hex[hash[i] & 0x0f]);
    }
    return result;
}

RuntimeInstanceState ParsePodmanState(const std::string& raw_value)
{
    const auto first = raw_value.find_first_not_of(" \t\r\n");
    const auto last = raw_value.find_last_not_of(" \t\r\n");
    const std::string value = first == std::string::npos ? std::string{} : raw_value.substr(first, last - first + 1);
    if (value == "created") return RuntimeInstanceState::Created;
    if (value == "running") return RuntimeInstanceState::Running;
    if (value == "paused") return RuntimeInstanceState::Suspended;
    if (value == "exited" || value == "stopped") return RuntimeInstanceState::Stopped;
    if (value == "dead") return RuntimeInstanceState::Failed;
    return RuntimeInstanceState::Unknown;
}

RuntimeInstanceState ParseVirshState(const std::string& value)
{
    std::string normalized = value;
    std::transform(normalized.begin(), normalized.end(), normalized.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (normalized.find("running") != std::string::npos) return RuntimeInstanceState::Running;
    if (normalized.find("paused") != std::string::npos) return RuntimeInstanceState::Suspended;
    if (normalized.find("shut off") != std::string::npos) return RuntimeInstanceState::Stopped;
    if (normalized.find("in shutdown") != std::string::npos) return RuntimeInstanceState::Stopping;
    return RuntimeInstanceState::Unknown;
}

} // namespace

std::string ComputeBackendResourcePolicyDigest(
    const WorkspaceBackendDefinition& definition, const std::string& substrate)
{
    if (definition.cpu_limit == 0 || definition.memory_limit_mb == 0 ||
        definition.storage_limit_gib == 0 ||
        (substrate != "container" && substrate != "sandbox" && substrate != "vm"))
        return {};
    if (substrate == "vm" && definition.process_limit != 0)
        return {};
    const auto canonical = std::string("sovereign-backend-resource-policy-v2|") + substrate +
        "|cpu=" + std::to_string(definition.cpu_limit) +
        "|memory_mb=" + std::to_string(definition.memory_limit_mb) +
        "|pids=" + std::to_string(definition.process_limit) +
        "|storage_gib=" + std::to_string(definition.storage_limit_gib);
    return Sha256Text(canonical);
}

std::string ComputeBackendIsolationPolicyDigest(const std::string& substrate)
{
    if (substrate == "container" || substrate == "sandbox")
        return Sha256Text("sovereign-backend-isolation-policy-v3|podman-rootless|cgroup-parent=provider-process-scope|network=none|readonly-rootfs=true|userns=keep-id|cap-drop=all|no-new-privileges=true|workspace-data-volume-only|luks2-encrypted|capacity-capped|tmpfs-noexec-nosuid");
    if (substrate == "vm")
        return Sha256Text("sovereign-backend-isolation-policy-v1|libvirt-qemu-session|kvm-domain|no-network-interface|no-host-device|qcow2-overlay|guest-process-limit-owner-managed");
    return {};
}

HybridRuntimeSupervisor::HybridRuntimeSupervisor(
    HybridRuntimeSupervisorConfig config, RuntimeCommandRunner runner,
    std::shared_ptr<const sovereign::platform::WorkspaceStorageSecurityProvider>
        storage_security_provider)
    : config_(std::move(config)), runner_(std::move(runner)),
      storage_security_provider_(storage_security_provider ? std::move(storage_security_provider) :
          sovereign::platform::CreateNativeWorkspaceStorageSecurityProvider())
{
    if (!runner_) {
        const auto process_provider = sovereign::platform::CreateNativeProcessProvider();
        runner_ = [process_provider](const std::vector<std::string>& argv,
                                     const platform::ProcessOptions& options) {
            return process_provider->Run(argv, options);
        };
    }
}

bool HybridRuntimeSupervisor::IsSupportedSubstrate(const std::string& substrate) noexcept
{
    return substrate == "container" || substrate == "sandbox" || substrate == "vm";
}

std::string HybridRuntimeSupervisor::ComputeRuntimeInstanceId(
    const std::string& workspace_slug, std::uint64_t generation)
{
    ProviderRequestContext context;
    context.workspace_slug = workspace_slug;
    context.instance_generation = generation;
    return InstanceName(context);
}

RuntimeProviderError HybridRuntimeSupervisor::DescribeWorkspaceBackend(
    const std::string& workspace_slug, const std::string& substrate,
    WorkspaceRuntimeBackendInfo& info) const
{
    const auto found = config_.workspaces.find(workspace_slug);
    if (found == config_.workspaces.end() || found->second.workspace_slug != workspace_slug)
        return RuntimeProviderError::InvalidRequest;
    if (!IsSupportedSubstrate(substrate))
        return RuntimeProviderError::UnsupportedOperation;

    const auto& definition = found->second;
    const auto resource_digest = ComputeBackendResourcePolicyDigest(definition, substrate);
    const auto isolation_digest = ComputeBackendIsolationPolicyDigest(substrate);
    if (definition.image_digest.size() != 71 || definition.image_digest.rfind("sha256:", 0) != 0 ||
        resource_digest.empty() || isolation_digest.empty())
        return RuntimeProviderError::ProviderDescriptorMismatch;

    info.image_digest = definition.image_digest;
    info.resource_policy_digest = resource_digest;
    info.isolation_policy_digest = isolation_digest;
    info.cpu_limit = definition.cpu_limit;
    info.memory_limit_mb = definition.memory_limit_mb;
    info.process_limit = definition.process_limit;
    info.storage_limit_gib = definition.storage_limit_gib;
    return RuntimeProviderError::Ok;
}

std::string HybridRuntimeSupervisor::CatalogDigest() const
{
    std::string canonical = "sovereign-workspace-backend-catalog-v2";
    auto append = [&canonical](const std::string& value) {
        const auto size = static_cast<std::uint32_t>(value.size());
        for (int shift = 24; shift >= 0; shift -= 8)
            canonical.push_back(static_cast<char>((size >> shift) & 0xffU));
        canonical.append(value);
    };
    for (const auto& [slug, definition] : config_.workspaces)
    {
        append(slug);
        append(definition.workspace_slug);
        append(definition.image_digest);
        append(definition.container_image_reference);
        append(definition.vm_base_image.generic_string());
        append(std::to_string(definition.cpu_limit));
        append(std::to_string(definition.memory_limit_mb));
        append(std::to_string(definition.process_limit));
        append(std::to_string(definition.storage_limit_gib));
    }
    return Sha256Text(canonical);
}

BackendExecutionResult HybridRuntimeSupervisor::Run(
    const std::vector<std::string>& argv, bool capture_stdout, const std::string& stdin_data,
    std::chrono::milliseconds timeout_override, std::size_t max_stdout_bytes,
    bool allow_nonzero_exit) const
{
    platform::ProcessOptions options;
    options.timeout = timeout_override > std::chrono::milliseconds::zero() ? timeout_override : config_.command_timeout;
    options.capture_stdout = capture_stdout;
    options.inherit_output = argv.size() > 1 && argv.front() == config_.podman_binary &&
        (argv[1] == "create" || argv[1] == "inspect" || argv[1] == "start");
    options.max_stdout_bytes = max_stdout_bytes;
    options.stdin_data = stdin_data;
    const auto process = runner_(argv, options);
    BackendExecutionResult result;
    result.exit_status = process.exit_code;
    result.stdout_data = process.stdout_data;
    if (!process.started || process.timed_out || process.output_limit_exceeded)
    {
        result.error = RuntimeProviderError::Unavailable;
        result.outcome = RuntimeOutcome::Failed;
        result.detail_code = process.timed_out ? "backend_command_timeout" :
            (process.output_limit_exceeded ? "backend_output_limit" : "backend_command_start_failed");
        result.provider_health = ProviderHealthState::Degraded;
        return result;
    }
    if (process.exit_code != 0)
    {
        result.error = allow_nonzero_exit ? RuntimeProviderError::Ok : RuntimeProviderError::ProviderRejected;
        result.outcome = RuntimeOutcome::Failed;
        result.detail_code = "backend_command_nonzero_exit:" + (argv.size() > 1 ? argv[1] : std::string("unknown"));
        result.provider_health = allow_nonzero_exit ? ProviderHealthState::Healthy : ProviderHealthState::Degraded;
        return result;
    }
    result.error = RuntimeProviderError::Ok;
    result.outcome = RuntimeOutcome::Succeeded;
    result.provider_health = ProviderHealthState::Healthy;
    return result;
}

bool HybridRuntimeSupervisor::AttestPodmanPolicy(
    const std::string& instance, const std::filesystem::path& data_path,
    const WorkspaceBackendDefinition& definition, std::string& observed) const
{
    if (data_path.string().find('|') != std::string::npos)
        return false;
    const auto inspection = Run({config_.podman_binary, "inspect", "--format",
        "{{.HostConfig.CgroupParent}}|{{.HostConfig.NetworkMode}}|{{.HostConfig.ReadonlyRootfs}}|{{.HostConfig.PidsLimit}}|"
        "{{.HostConfig.Memory}}|{{.HostConfig.NanoCpus}}|{{json .HostConfig.CapDrop}}|"
        "{{json .HostConfig.SecurityOpt}}|{{.HostConfig.UsernsMode}}|{{json .Mounts}}|"
        "{{json .HostConfig.Tmpfs}}", instance}, true);
    if (!inspection.Ok())
        return false;
    std::vector<std::string> fields;
    std::size_t start = 0;
    while (start <= inspection.stdout_data.size())
    {
        const auto end = inspection.stdout_data.find('|', start);
        fields.push_back(inspection.stdout_data.substr(start,
            end == std::string::npos ? std::string::npos : end - start));
        if (end == std::string::npos) break;
        start = end + 1;
    }
    if (fields.size() != 11)
        return false;
    const auto memory_bytes = static_cast<std::uint64_t>(definition.memory_limit_mb) * 1024ULL * 1024ULL;
    const auto nano_cpus = static_cast<std::uint64_t>(definition.cpu_limit) * 1000000000ULL;
    const auto& mounts = fields[9];
    const auto& tmpfs = fields[10];
    const bool all_default_caps_dropped = fields[6].find("\"ALL\"") != std::string::npos ||
        (fields[6].find("CAP_CHOWN") != std::string::npos &&
         fields[6].find("CAP_DAC_OVERRIDE") != std::string::npos &&
         fields[6].find("CAP_FOWNER") != std::string::npos &&
         fields[6].find("CAP_FSETID") != std::string::npos &&
         fields[6].find("CAP_KILL") != std::string::npos &&
         fields[6].find("CAP_NET_BIND_SERVICE") != std::string::npos &&
         fields[6].find("CAP_SETFCAP") != std::string::npos &&
         fields[6].find("CAP_SETGID") != std::string::npos &&
         fields[6].find("CAP_SETPCAP") != std::string::npos &&
         fields[6].find("CAP_SETUID") != std::string::npos &&
         fields[6].find("CAP_SYS_CHROOT") != std::string::npos);
    // Podman normalizes rootless --userns=keep-id to "private" in HostConfig.UsernsMode.
    // cgroupfs resolves this relative parent beneath the daemon's delegated cgroup.
    const auto expected_cgroup_parent = PodmanCgroupParent();
    if (expected_cgroup_parent.empty() || fields[0] != expected_cgroup_parent)
    { observed = "cgroup_parent_mismatch"; return false; }
    if (fields[1] != "none" || fields[2] != "true" ||
        fields[3] != std::to_string(definition.process_limit) ||
        fields[4] != std::to_string(memory_bytes) || fields[5] != std::to_string(nano_cpus) ||
        !all_default_caps_dropped ||
        fields[7].find("no-new-privileges") == std::string::npos || fields[8] != "private" ||
        mounts.find(data_path.string()) == std::string::npos ||
        mounts.find("/workspace/data") == std::string::npos || mounts.find("\"RW\":true") == std::string::npos ||
        tmpfs.find("/tmp") == std::string::npos || tmpfs.find("/proc/sys") != std::string::npos || tmpfs.find("noexec") == std::string::npos ||
        tmpfs.find("nosuid") == std::string::npos)
        return false;
    observed = ComputeBackendResourcePolicyDigest(definition, "container");
    return !observed.empty();
}

bool HybridRuntimeSupervisor::AttestKvmPolicy(
    const std::string& instance, const std::filesystem::path& overlay_path,
    const WorkspaceBackendDefinition& definition, std::string& observed) const
{
    const auto inspection = Run({config_.virsh_binary, "-c", config_.libvirt_uri,
        "dumpxml", instance}, true);
    if (!inspection.Ok())
        return false;
    const auto& xml = inspection.stdout_data;
    const auto memory = "<memory unit='MiB'>" + std::to_string(definition.memory_limit_mb) + "</memory>";
    const auto vcpu = "<vcpu placement='static'>" + std::to_string(definition.cpu_limit) + "</vcpu>";
    if (xml.find("<domain type='kvm'>") == std::string::npos &&
        xml.find("<domain type=\"kvm\">") == std::string::npos)
        return false;
    if (xml.find(memory) == std::string::npos || xml.find(vcpu) == std::string::npos ||
        xml.find(XmlEscape(overlay_path.string())) == std::string::npos ||
        xml.find("<interface") != std::string::npos || xml.find("<hostdev") != std::string::npos)
        return false;
    observed = ComputeBackendResourcePolicyDigest(definition, "vm");
    return !observed.empty();
}

BackendExecutionResult HybridRuntimeSupervisor::Execute(const RuntimeOperationRequest& request) const
{
    const auto validation = ValidateRuntimeRequest(request);
    if (validation != RuntimeProviderError::Ok)
        return {validation, RuntimeOutcome::Rejected, RuntimeInstanceState::Unknown,
            ProviderHealthState::Unknown, {}, "runtime_request_invalid"};
    const auto operation = OperationOf(request.payload);
    if (operation == RuntimeOperation::ProbeProvider)
    {
        auto podman = Run({config_.podman_binary, "info", "--format", "{{.Host.Security.Rootless}}"}, true);
        const auto rootless_start = podman.stdout_data.find_first_not_of(" \t\r\n");
        const auto rootless_end = podman.stdout_data.find_last_not_of(" \t\r\n");
        const auto rootless_value = rootless_start == std::string::npos ? std::string{} :
            podman.stdout_data.substr(rootless_start, rootless_end - rootless_start + 1);
        if (podman.Ok() && rootless_value != "true")
            podman.error = RuntimeProviderError::GovernanceDenied;
        auto kvm = config_.libvirt_uri == "qemu:///session" ?
            Run({config_.virsh_binary, "-c", config_.libvirt_uri, "capabilities"}, true) :
            BackendExecutionResult{RuntimeProviderError::GovernanceDenied, RuntimeOutcome::Rejected,
                RuntimeInstanceState::Unknown, ProviderHealthState::Unknown, {}, "libvirt_system_scope_not_permitted"};
        if (kvm.Ok() && kvm.stdout_data.find("<domain type=\"kvm\">") == std::string::npos &&
            kvm.stdout_data.find("<domain type='kvm'>") == std::string::npos)
            kvm.error = RuntimeProviderError::Unavailable;
        if (!podman.Ok() && !kvm.Ok())
            return {RuntimeProviderError::Unavailable, RuntimeOutcome::Failed,
                RuntimeInstanceState::Unknown, ProviderHealthState::Offline, {},
                "both_runtime_backends_unavailable"};
        auto result = podman.Ok() && kvm.Ok() ? podman : (podman.Ok() ? podman : kvm);
        result.provider_health = podman.Ok() && kvm.Ok() ? ProviderHealthState::Healthy : ProviderHealthState::Degraded;
        result.detail_code = result.provider_health == ProviderHealthState::Healthy ?
            "hybrid_backends_available" : "one_runtime_backend_unavailable";
        return result;
    }
    if (!IsSupportedSubstrate(request.context.substrate))
        return {RuntimeProviderError::UnsupportedOperation, RuntimeOutcome::Rejected,
            RuntimeInstanceState::Unknown, ProviderHealthState::Unknown, {}, "unsupported_workspace_substrate"};
    if (request.context.substrate == "vm")
        return ExecuteKvm(request);
    return ExecutePodman(request);
}

BackendExecutionResult HybridRuntimeSupervisor::ExecutePodman(const RuntimeOperationRequest& request) const
{
    const auto& context = request.context;
    const auto definition = config_.workspaces.find(context.workspace_slug);
    if (definition == config_.workspaces.end() || definition->second.workspace_slug != context.workspace_slug ||
        definition->second.image_digest != context.image_digest)
        return {RuntimeProviderError::ProviderDescriptorMismatch, RuntimeOutcome::Rejected,
            RuntimeInstanceState::Unknown, ProviderHealthState::Unknown, {}, "workspace_image_not_pinned"};
    const auto& workspace = definition->second;
    const auto resource_digest = ComputeBackendResourcePolicyDigest(workspace, context.substrate);
    const auto isolation_digest = ComputeBackendIsolationPolicyDigest(context.substrate);
    if (resource_digest.empty() || isolation_digest.empty() ||
        context.resource_policy_digest != resource_digest || context.isolation_policy_digest != isolation_digest)
        return {RuntimeProviderError::ProviderDescriptorMismatch, RuntimeOutcome::Rejected,
            RuntimeInstanceState::Unknown, ProviderHealthState::Unknown, {}, "requested_backend_policy_digest_mismatch"};
    auto rootless = Run({config_.podman_binary, "info", "--format", "{{.Host.Security.Rootless}}"}, true);
    const auto rootless_start = rootless.stdout_data.find_first_not_of(" \t\r\n");
    const auto rootless_end = rootless.stdout_data.find_last_not_of(" \t\r\n");
    const auto rootless_value = rootless_start == std::string::npos ? std::string{} :
        rootless.stdout_data.substr(rootless_start, rootless_end - rootless_start + 1);
    if (!rootless.Ok() || rootless_value != "true")
        return {RuntimeProviderError::GovernanceDenied, RuntimeOutcome::Rejected,
            RuntimeInstanceState::Unknown, ProviderHealthState::Degraded, {}, "podman_must_run_rootless"};
    const std::string instance = context.runtime_instance_id.empty() ? InstanceName(context) : context.runtime_instance_id;
    if (!context.runtime_instance_id.empty() && !IsSafeInstanceId(context))
        return {RuntimeProviderError::InvalidRequest, RuntimeOutcome::Rejected,
            RuntimeInstanceState::Unknown, ProviderHealthState::Unknown, {}, "runtime_instance_id_mismatch"};
    const auto expected_suffix = "@" + context.image_digest;
    if (workspace.container_image_reference.size() <= expected_suffix.size() ||
        workspace.container_image_reference.compare(workspace.container_image_reference.size() - expected_suffix.size(),
            expected_suffix.size(), expected_suffix) != 0)
        return {RuntimeProviderError::ProviderDescriptorMismatch, RuntimeOutcome::Rejected,
            RuntimeInstanceState::Unknown, ProviderHealthState::Unknown, {}, "container_image_reference_not_digest_pinned"};

    const auto operation = OperationOf(request.payload);
    const auto data_path = config_.data_root / context.workspace_slug;
    if (config_.require_workspace_data_mounts &&
        (operation == RuntimeOperation::Provision || operation == RuntimeOperation::Start ||
         operation == RuntimeOperation::Restart || operation == RuntimeOperation::Execute) &&
        (!storage_security_provider_ ||
         !storage_security_provider_->InspectEncryptedWorkspaceVolume(
             data_path, workspace.storage_limit_gib)))
        return {RuntimeProviderError::GovernanceDenied, RuntimeOutcome::Rejected,
            RuntimeInstanceState::Unknown, ProviderHealthState::Degraded, {},
            "workspace_data_volume_not_ready"};
    if (operation == RuntimeOperation::Provision)
    {
        if (!storage_security_provider_ ||
            !storage_security_provider_->EnsurePrivateDirectory(config_.data_root) ||
            !storage_security_provider_->EnsurePrivateDirectory(data_path))
            return {RuntimeProviderError::Unavailable, RuntimeOutcome::Failed,
                RuntimeInstanceState::Unknown, ProviderHealthState::Degraded, {}, "workspace_data_directory_unavailable"};
        const auto cpu = std::to_string(workspace.cpu_limit);
        const auto memory = std::to_string(workspace.memory_limit_mb) + "m";
        const auto pids = std::to_string(workspace.process_limit);
        const auto cgroup_parent = PodmanCgroupParent();
        if (cgroup_parent.empty())
            return {RuntimeProviderError::Unavailable, RuntimeOutcome::Failed,
                RuntimeInstanceState::Unknown, ProviderHealthState::Degraded, {},
                "podman_cgroup_delegation_unavailable"};
        auto result = Run({config_.podman_binary, "create", "--name", instance,
            "--cgroup-parent=" + cgroup_parent,
            "--pull=never", "--label", "io.sovereign.workspace=" + context.workspace_slug,
            "--label", "io.sovereign.image-digest=" + context.image_digest,
            "--network=none", "--init", "--read-only", "--userns=keep-id", "--cap-drop=ALL",
            "--security-opt=no-new-privileges", "--pids-limit", pids,
            "--memory", memory, "--cpus", cpu,
            "--volume", data_path.string() + ":/workspace/data:rw",
            "--tmpfs", "/tmp:rw,noexec,nosuid,size=64m",
            workspace.container_image_reference}, true);
        if (result.Ok())
        {
            auto observed = Run({config_.podman_binary, "inspect", "--format", "{{.State.Status}}", instance}, true);
            if (!observed.Ok() || ParsePodmanState(observed.stdout_data) != RuntimeInstanceState::Created)
                return {RuntimeProviderError::ProviderRejected, RuntimeOutcome::Failed,
                    RuntimeInstanceState::Unknown, ProviderHealthState::Degraded, instance,
                    "podman_create_state_not_confirmed"};
            std::string observed_resource_digest;
            if (!AttestPodmanPolicy(instance, data_path, workspace, observed_resource_digest))
                return {RuntimeProviderError::ProviderRejected, RuntimeOutcome::Failed,
                    RuntimeInstanceState::Unknown, ProviderHealthState::Degraded, instance,
                    "podman_applied_policy_attestation_failed:" + observed_resource_digest};
            result.runtime_instance_id = instance;
            result.state = RuntimeInstanceState::Created;
            result.stdout_data = observed.stdout_data;
            result.observed_resource_policy_digest = observed_resource_digest;
            result.observed_isolation_policy_digest = isolation_digest;
        }
        return result;
    }

    std::string observed_resource_digest;
    if (!AttestPodmanPolicy(instance, config_.data_root / context.workspace_slug,
            workspace, observed_resource_digest))
        return {RuntimeProviderError::ProviderRejected, RuntimeOutcome::Failed,
            RuntimeInstanceState::Unknown, ProviderHealthState::Degraded, instance,
            "podman_applied_policy_attestation_failed:" + observed_resource_digest};
    if (operation == RuntimeOperation::Execute)
    {
        const auto& execute = std::get<ExecuteRequest>(request.payload);
        if (execute.arguments.empty() || execute.arguments.front().empty() ||
            execute.capability_id != "workspace.runtime.execute")
            return {RuntimeProviderError::InvalidRequest, RuntimeOutcome::Rejected,
                RuntimeInstanceState::Unknown, ProviderHealthState::Unknown, instance,
                "workspace_execute_request_invalid"};

        const auto observed = Run({config_.podman_binary, "inspect", "--format", "{{.State.Status}}", instance}, true);
        const auto observed_state = observed.Ok() ? ParsePodmanState(observed.stdout_data) : RuntimeInstanceState::Unknown;
        if (!observed.Ok() || observed_state != RuntimeInstanceState::Running)
        {
            BackendExecutionResult failed{RuntimeProviderError::ProviderRejected, RuntimeOutcome::Failed,
                observed_state, ProviderHealthState::Degraded, instance, "workspace_container_not_running"};
            failed.observed_resource_policy_digest = observed_resource_digest;
            failed.observed_isolation_policy_digest = isolation_digest;
            return failed;
        }

        std::string working_directory = "/workspace/data";
        if (!execute.working_directory_relative.empty() && execute.working_directory_relative != ".")
            working_directory += "/" + execute.working_directory_relative;
        std::vector<std::string> exec_argv{config_.podman_binary, "exec", "--user", "1001:991", "--workdir", working_directory, instance};
        exec_argv.insert(exec_argv.end(), execute.arguments.begin(), execute.arguments.end());
        auto result = Run(exec_argv, true, {}, std::chrono::milliseconds(execute.timeout_ms), 2048, true);
        result.runtime_instance_id = instance;
        result.state = RuntimeInstanceState::Running;
        result.observed_resource_policy_digest = observed_resource_digest;
        result.observed_isolation_policy_digest = isolation_digest;
        return result;
    }

    std::vector<std::string> argv{config_.podman_binary};
    RuntimeInstanceState expected_state = RuntimeInstanceState::Unknown;
    switch (operation)
    {
        case RuntimeOperation::Start: argv.insert(argv.end(), {"start", instance}); expected_state = RuntimeInstanceState::Running; break;
        case RuntimeOperation::Stop: argv.insert(argv.end(), {"stop", "--time", "30", instance}); expected_state = RuntimeInstanceState::Stopped; break;
        case RuntimeOperation::Restart: argv.insert(argv.end(), {"restart", "--time", "30", instance}); expected_state = RuntimeInstanceState::Running; break;
        case RuntimeOperation::Suspend: argv.insert(argv.end(), {"pause", instance}); expected_state = RuntimeInstanceState::Suspended; break;
        case RuntimeOperation::InspectInstance:
            argv.insert(argv.end(), {"inspect", "--format", "{{.State.Status}}", instance});
            break;
        case RuntimeOperation::Destroy: argv.insert(argv.end(), {"rm", instance}); expected_state = RuntimeInstanceState::Destroyed; break;
        default:
            return {RuntimeProviderError::UnsupportedOperation, RuntimeOutcome::Rejected,
                RuntimeInstanceState::Unknown, ProviderHealthState::Healthy, instance, "podman_operation_not_implemented"};
    }
    auto result = Run(argv, operation == RuntimeOperation::InspectInstance);
    result.runtime_instance_id = instance;
    if (result.Ok())
    {
        if (operation == RuntimeOperation::Destroy)
            result.state = RuntimeInstanceState::Destroyed;
        else if (operation == RuntimeOperation::InspectInstance)
            result.state = ParsePodmanState(result.stdout_data);
        else
        {
            auto observed = Run({config_.podman_binary, "inspect", "--format", "{{.State.Status}}", instance}, true);
            if (!observed.Ok())
                return {RuntimeProviderError::ProviderRejected, RuntimeOutcome::Failed,
                    RuntimeInstanceState::Unknown, ProviderHealthState::Degraded, instance,
                    "podman_post_operation_inspect_failed"};
            result.state = ParsePodmanState(observed.stdout_data);
            result.stdout_data = observed.stdout_data;
            if (result.state != expected_state)
            {
                result.outcome = RuntimeOutcome::Running;
                result.detail_code = "podman_state_transition_pending";
            }
        }
    }
    if (result.Ok())
    {
        result.observed_resource_policy_digest = observed_resource_digest;
        result.observed_isolation_policy_digest = isolation_digest;
    }
    return result;
}

BackendExecutionResult HybridRuntimeSupervisor::ExecuteKvm(const RuntimeOperationRequest& request) const
{
    const auto& context = request.context;
    if (config_.libvirt_uri != "qemu:///session")
        return {RuntimeProviderError::GovernanceDenied, RuntimeOutcome::Rejected,
            RuntimeInstanceState::Unknown, ProviderHealthState::Unknown, {}, "libvirt_system_scope_not_permitted"};
    const auto definition = config_.workspaces.find(context.workspace_slug);
    if (definition == config_.workspaces.end() || definition->second.workspace_slug != context.workspace_slug ||
        definition->second.image_digest != context.image_digest)
        return {RuntimeProviderError::ProviderDescriptorMismatch, RuntimeOutcome::Rejected,
            RuntimeInstanceState::Unknown, ProviderHealthState::Unknown, {}, "workspace_image_not_pinned"};
    const auto& workspace = definition->second;
    const auto resource_digest = ComputeBackendResourcePolicyDigest(workspace, context.substrate);
    const auto isolation_digest = ComputeBackendIsolationPolicyDigest(context.substrate);
    if (resource_digest.empty() || isolation_digest.empty() ||
        context.resource_policy_digest != resource_digest || context.isolation_policy_digest != isolation_digest)
        return {RuntimeProviderError::ProviderDescriptorMismatch, RuntimeOutcome::Rejected,
            RuntimeInstanceState::Unknown, ProviderHealthState::Unknown, {}, "requested_backend_policy_digest_mismatch"};
    if (workspace.process_limit != 0)
        return {RuntimeProviderError::UnsupportedOperation, RuntimeOutcome::Rejected,
            RuntimeInstanceState::Unknown, ProviderHealthState::Unknown, {}, "kvm_guest_process_limit_requires_guest_policy"};
    const std::string instance = context.runtime_instance_id.empty() ? InstanceName(context) : context.runtime_instance_id;
    if (!context.runtime_instance_id.empty() && !IsSafeInstanceId(context))
        return {RuntimeProviderError::InvalidRequest, RuntimeOutcome::Rejected,
            RuntimeInstanceState::Unknown, ProviderHealthState::Unknown, {}, "runtime_instance_id_mismatch"};
    const auto operation = OperationOf(request.payload);
    const auto data_path = config_.data_root / context.workspace_slug;
    const auto overlay_path = data_path / (instance + ".qcow2");
    if (config_.require_workspace_data_mounts &&
        (operation == RuntimeOperation::Provision || operation == RuntimeOperation::Start ||
         operation == RuntimeOperation::Restart) &&
        (!storage_security_provider_ || !storage_security_provider_->InspectEncryptedWorkspaceVolume(
            data_path, workspace.storage_limit_gib)))
        return {RuntimeProviderError::GovernanceDenied, RuntimeOutcome::Rejected,
            RuntimeInstanceState::Unknown, ProviderHealthState::Degraded, {},
            "workspace_data_volume_not_ready"};

    if (operation == RuntimeOperation::Provision)
    {
        std::string base_digest;
        std::error_code ec;
        const auto base_status = std::filesystem::symlink_status(workspace.vm_base_image, ec);
        if (ec || std::filesystem::is_symlink(base_status) || !std::filesystem::is_regular_file(base_status) ||
            !Sha256File(workspace.vm_base_image, base_digest) || base_digest != context.image_digest)
            return {RuntimeProviderError::ProviderDescriptorMismatch, RuntimeOutcome::Rejected,
                RuntimeInstanceState::Unknown, ProviderHealthState::Unknown, {}, "vm_base_image_digest_mismatch"};
        if (!storage_security_provider_ ||
            !storage_security_provider_->EnsurePrivateDirectory(config_.data_root) ||
            !storage_security_provider_->EnsurePrivateDirectory(data_path))
            return {RuntimeProviderError::Unavailable, RuntimeOutcome::Failed,
                RuntimeInstanceState::Unknown, ProviderHealthState::Degraded, {}, "workspace_data_directory_unavailable"};
        auto overlay = Run({config_.qemu_img_binary, "create", "-f", "qcow2", "-F", "qcow2",
            "-b", workspace.vm_base_image.string(), overlay_path.string()}, true);
        if (!overlay.Ok())
            return overlay;
        const auto xml_path = data_path / (instance + ".xml");
        const std::string xml = "<domain type='kvm'><name>" + XmlEscape(instance) +
            "</name><memory unit='MiB'>" + std::to_string(workspace.memory_limit_mb) +
            "</memory><vcpu placement='static'>" + std::to_string(workspace.cpu_limit) +
            "</vcpu><os><type arch='x86_64' machine='q35'>hvm</type><boot dev='hd'/></os>"
            "<features><acpi/></features><devices><disk type='file' device='disk'>"
            "<driver name='qemu' type='qcow2'/><source file='" + XmlEscape(overlay_path.string()) +
            "'/><target dev='vda' bus='virtio'/></disk><console type='pty'>"
            "<target type='serial' port='0'/></console></devices><on_poweroff>destroy</on_poweroff>"
            "<on_reboot>restart</on_reboot><on_crash>destroy</on_crash></domain>";
        {
            std::ofstream file(xml_path, std::ios::binary | std::ios::trunc);
            if (!file || !(file << xml) || !file.flush())
                return {RuntimeProviderError::Unavailable, RuntimeOutcome::Failed,
                    RuntimeInstanceState::Unknown, ProviderHealthState::Degraded, {}, "vm_domain_xml_write_failed"};
        }
        std::filesystem::permissions(xml_path, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
            std::filesystem::perm_options::replace, ec);
        if (ec)
            return {RuntimeProviderError::Unavailable, RuntimeOutcome::Failed,
                RuntimeInstanceState::Unknown, ProviderHealthState::Degraded, {}, "vm_domain_xml_permissions_failed"};
        auto define = Run({config_.virsh_binary, "-c", config_.libvirt_uri, "define", xml_path.string()}, true);
        if (define.Ok())
        {
            auto observed = Run({config_.virsh_binary, "-c", config_.libvirt_uri,
                "domstate", instance, "--reason"}, true);
            if (!observed.Ok() || ParseVirshState(observed.stdout_data) != RuntimeInstanceState::Stopped)
                return {RuntimeProviderError::ProviderRejected, RuntimeOutcome::Failed,
                    RuntimeInstanceState::Unknown, ProviderHealthState::Degraded, instance,
                    "libvirt_domain_definition_not_confirmed"};
            std::string observed_resource_digest;
            if (!AttestKvmPolicy(instance, overlay_path, workspace, observed_resource_digest))
                return {RuntimeProviderError::ProviderRejected, RuntimeOutcome::Failed,
                    RuntimeInstanceState::Unknown, ProviderHealthState::Degraded, instance,
                    "libvirt_applied_policy_attestation_failed"};
            define.runtime_instance_id = instance;
            define.state = RuntimeInstanceState::Created;
            define.stdout_data = observed.stdout_data;
            define.observed_resource_policy_digest = observed_resource_digest;
            define.observed_isolation_policy_digest = isolation_digest;
        }
        return define;
    }

    std::string observed_resource_digest;
    if (!AttestKvmPolicy(instance, overlay_path, workspace, observed_resource_digest))
        return {RuntimeProviderError::ProviderRejected, RuntimeOutcome::Failed,
            RuntimeInstanceState::Unknown, ProviderHealthState::Degraded, instance,
            "libvirt_applied_policy_attestation_failed"};
    std::vector<std::string> argv{config_.virsh_binary, "-c", config_.libvirt_uri};
    RuntimeInstanceState expected_state = RuntimeInstanceState::Unknown;
    switch (operation)
    {
        case RuntimeOperation::Start: argv.insert(argv.end(), {"start", instance}); expected_state = RuntimeInstanceState::Running; break;
        case RuntimeOperation::Stop: argv.insert(argv.end(), {"shutdown", instance}); expected_state = RuntimeInstanceState::Stopped; break;
        case RuntimeOperation::Restart: argv.insert(argv.end(), {"reboot", instance}); expected_state = RuntimeInstanceState::Running; break;
        case RuntimeOperation::Suspend: argv.insert(argv.end(), {"suspend", instance}); expected_state = RuntimeInstanceState::Suspended; break;
        case RuntimeOperation::InspectInstance: argv.insert(argv.end(), {"domstate", instance, "--reason"}); break;
        case RuntimeOperation::Destroy:
        {
            auto observed = Run({config_.virsh_binary, "-c", config_.libvirt_uri,
                "domstate", instance, "--reason"}, true);
            if (!observed.Ok())
                return {RuntimeProviderError::ProviderRejected, RuntimeOutcome::Failed,
                    RuntimeInstanceState::Unknown, ProviderHealthState::Degraded, instance,
                    "libvirt_domain_state_unavailable_before_destroy"};
            const auto current_state = ParseVirshState(observed.stdout_data);
            if (current_state == RuntimeInstanceState::Running || current_state == RuntimeInstanceState::Suspended)
            {
                auto stopped = Run({config_.virsh_binary, "-c", config_.libvirt_uri, "destroy", instance}, true);
                if (!stopped.Ok())
                    return stopped;
            }
            else if (current_state != RuntimeInstanceState::Stopped)
                return {RuntimeProviderError::ProviderRejected, RuntimeOutcome::Failed,
                    current_state, ProviderHealthState::Degraded, instance,
                    "libvirt_domain_state_not_safe_to_undefine"};
            argv.insert(argv.end(), {"undefine", instance});
            expected_state = RuntimeInstanceState::Destroyed;
            break;
        }
        default:
            return {RuntimeProviderError::UnsupportedOperation, RuntimeOutcome::Rejected,
                RuntimeInstanceState::Unknown, ProviderHealthState::Healthy, instance, "kvm_operation_not_implemented"};
    }
    auto result = Run(argv, operation == RuntimeOperation::InspectInstance);
    result.runtime_instance_id = instance;
    if (result.Ok())
    {
        if (operation == RuntimeOperation::Destroy)
            result.state = RuntimeInstanceState::Destroyed;
        else if (operation == RuntimeOperation::InspectInstance)
            result.state = ParseVirshState(result.stdout_data);
        else
        {
            auto observed = Run({config_.virsh_binary, "-c", config_.libvirt_uri,
                "domstate", instance, "--reason"}, true);
            if (!observed.Ok())
                return {RuntimeProviderError::ProviderRejected, RuntimeOutcome::Failed,
                    RuntimeInstanceState::Unknown, ProviderHealthState::Degraded, instance,
                    "libvirt_post_operation_inspect_failed"};
            result.state = ParseVirshState(observed.stdout_data);
            result.stdout_data = observed.stdout_data;
            if (result.state != expected_state)
            {
                result.outcome = RuntimeOutcome::Running;
                result.detail_code = "libvirt_state_transition_pending";
            }
        }
    }
    if (result.Ok())
    {
        result.observed_resource_policy_digest = observed_resource_digest;
        result.observed_isolation_policy_digest = isolation_digest;
    }
    return result;
}

} // namespace sovereign::workspace_runtime

namespace sovereign::workspace_runtime
{
namespace
{

std::uint64_t UnixNow()
{
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
}

bool SupportedProviderOperation(RuntimeOperation operation)
{
    switch (operation)
    {
        case RuntimeOperation::ProbeProvider:
        case RuntimeOperation::Provision:
        case RuntimeOperation::Start:
        case RuntimeOperation::Stop:
        case RuntimeOperation::Restart:
        case RuntimeOperation::Suspend:
        case RuntimeOperation::InspectInstance:
        case RuntimeOperation::Execute:
        case RuntimeOperation::Destroy:
            return true;
        default:
            return false;
    }
}

} // namespace

ProviderSigningIdentity::~ProviderSigningIdentity()
{
    OPENSSL_cleanse(ed25519_private_key.data(), ed25519_private_key.size());
}

ProviderSigningIdentity::ProviderSigningIdentity(ProviderSigningIdentity&& other) noexcept
    : key_id(std::move(other.key_id)), ed25519_private_key(other.ed25519_private_key)
{
    OPENSSL_cleanse(other.ed25519_private_key.data(), other.ed25519_private_key.size());
}

ProviderSigningIdentity& ProviderSigningIdentity::operator=(ProviderSigningIdentity&& other) noexcept
{
    if (this != &other)
    {
        OPENSSL_cleanse(ed25519_private_key.data(), ed25519_private_key.size());
        key_id = std::move(other.key_id);
        ed25519_private_key = other.ed25519_private_key;
        OPENSSL_cleanse(other.ed25519_private_key.data(), other.ed25519_private_key.size());
    }
    return *this;
}

HybridWorkspaceRuntimeProvider::HybridWorkspaceRuntimeProvider(
    HybridRuntimeSupervisor supervisor, ProviderSigningIdentity&& identity)
    : supervisor_(std::move(supervisor)), identity_(std::move(identity))
{
}

HybridWorkspaceRuntimeProvider::~HybridWorkspaceRuntimeProvider()
{
    OPENSSL_cleanse(identity_.ed25519_private_key.data(), identity_.ed25519_private_key.size());
}

ProviderDescriptor HybridRuntimeProviderDescriptor()
{
    ProviderDescriptor descriptor;
    descriptor.provider_id = "sovereign.hybrid.workspace-runtime";
    descriptor.provider_version = "1.1.0";
    descriptor.protocol_version = 1;
    descriptor.supported_substrates = {"container", "sandbox", "vm"};
    descriptor.supported_operations = {
        RuntimeOperation::ProbeProvider, RuntimeOperation::Provision, RuntimeOperation::Start,
        RuntimeOperation::Stop, RuntimeOperation::Restart, RuntimeOperation::Suspend,
        RuntimeOperation::InspectInstance, RuntimeOperation::Execute, RuntimeOperation::Destroy};
    descriptor.test_only = false;
    return descriptor;
}

ProviderDescriptor HybridWorkspaceRuntimeProvider::InspectProvider() const
{
    return HybridRuntimeProviderDescriptor();
}

bool HybridWorkspaceRuntimeProvider::Sign(
    const std::string& message, std::array<std::uint8_t, 64>& signature) const
{
    EVP_PKEY* key = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr,
        identity_.ed25519_private_key.data(), identity_.ed25519_private_key.size());
    if (key == nullptr)
        return false;
    EVP_MD_CTX* context = EVP_MD_CTX_new();
    if (context == nullptr)
    {
        EVP_PKEY_free(key);
        return false;
    }
    std::size_t signature_size = signature.size();
    const bool signed_ok = EVP_DigestSignInit(context, nullptr, nullptr, nullptr, key) == 1 &&
        EVP_DigestSign(context, signature.data(), &signature_size,
            reinterpret_cast<const unsigned char*>(message.data()), message.size()) == 1 &&
        signature_size == signature.size();
    EVP_MD_CTX_free(context);
    EVP_PKEY_free(key);
    return signed_ok;
}

ProviderHandshakeResponse HybridWorkspaceRuntimeProvider::Handshake(
    const ProviderHandshakeChallenge& challenge)
{
    ProviderHandshakeResponse response;
    response.descriptor = InspectProvider();
    if (challenge.provider_id != response.descriptor.provider_id ||
        challenge.provider_version != response.descriptor.provider_version ||
        challenge.protocol_version != response.descriptor.protocol_version ||
        challenge.descriptor_digest != ProviderDescriptorDigest(response.descriptor) ||
        identity_.key_id.empty())
        return response;
    response.challenge_id = challenge.challenge_id;
    response.session_id = challenge.session_id;
    response.session_nonce = challenge.session_nonce;
    response.core_host_id = challenge.core_host_id;
    response.signing_key_id = identity_.key_id;
    response.responded_at_unix = UnixNow();
    const auto message = CanonicalProviderHandshakeMessage(challenge, response);
    if (message.empty() || !Sign(message, response.signature))
        response.signing_key_id.clear();
    return response;
}

ProviderCallResult HybridWorkspaceRuntimeProvider::Submit(
    const ProviderSession& session, const RuntimeOperationRequest& request)
{
    ProviderCallResult call;
    const auto validation = ValidateRuntimeRequest(request);
    const auto operation = OperationOf(request.payload);
    if (validation != RuntimeProviderError::Ok)
    {
        call.error = validation;
        return call;
    }
    const auto descriptor = InspectProvider();
    const auto now = UnixNow();
    if (!SupportedProviderOperation(operation))
    {
        call.error = RuntimeProviderError::UnsupportedOperation;
        return call;
    }
    if (session.provider_id != descriptor.provider_id ||
        session.provider_version != descriptor.provider_version ||
        session.signing_key_id != identity_.key_id || session.session_id.empty() ||
        session.session_nonce.empty() || session.core_host_id != request.context.core_host_id ||
        session.issued_at_unix == 0 || session.expires_at_unix <= now ||
        request.context.issued_at_unix < session.issued_at_unix ||
        request.context.expires_at_unix > session.expires_at_unix)
    {
        call.error = RuntimeProviderError::SessionExpired;
        return call;
    }

    const auto backend = supervisor_.Execute(request);
    if (backend.error != RuntimeProviderError::Ok && !backend.detail_code.empty())
        std::fprintf(stderr, "workspace runtime backend failure: %s\n", backend.detail_code.c_str());
    if (backend.error == RuntimeProviderError::InvalidRequest ||
        backend.error == RuntimeProviderError::UnsupportedOperation ||
        backend.error == RuntimeProviderError::ProviderDescriptorMismatch ||
        backend.error == RuntimeProviderError::GovernanceDenied)
    {
        call.error = backend.error;
        return call;
    }

    ProviderReceipt receipt;
    receipt.provider_id = descriptor.provider_id;
    receipt.provider_version = descriptor.provider_version;
    receipt.provider_session_id = session.session_id;
    receipt.provider_session_nonce = session.session_nonce;
    receipt.core_host_id = session.core_host_id;
    receipt.operation = operation;
    receipt.outcome = backend.outcome;
    receipt.observed_state = backend.state;
    receipt.provider_health = operation == RuntimeOperation::ProbeProvider ?
        backend.provider_health : ProviderHealthState::Unknown;
    receipt.request_id = request.context.request_id;
    receipt.idempotency_key = request.context.idempotency_key;
    receipt.core_nonce = request.context.core_nonce;
    receipt.authorization_digest = request.context.authorization.authorization_digest;
    receipt.request_payload_digest = request.context.request_payload_digest;
    receipt.provider_sequence = sequence_.fetch_add(1, std::memory_order_relaxed) + 1;
    receipt.observed_at_unix = now;
    receipt.signing_key_id = identity_.key_id;
    if (operation != RuntimeOperation::ProbeProvider)
    {
        receipt.workspace_id_hex = request.context.workspace_id_hex;
        receipt.workspace_slug = request.context.workspace_slug;
        receipt.substrate = request.context.substrate;
        receipt.runtime_instance_id = backend.runtime_instance_id.empty() ?
            request.context.runtime_instance_id : backend.runtime_instance_id;
        receipt.instance_generation = operation == RuntimeOperation::Provision ? 1 : request.context.instance_generation;
        receipt.image_digest = request.context.image_digest;
        receipt.profile_digest = request.context.profile_digest;
        receipt.policy_digest = request.context.policy_digest;
        receipt.observed_resource_policy_digest = backend.observed_resource_policy_digest;
        receipt.observed_isolation_policy_digest = backend.observed_isolation_policy_digest;
        if (receipt.observed_resource_policy_digest.empty() || receipt.observed_isolation_policy_digest.empty())
        {
            call.error = RuntimeProviderError::ProviderRejected;
            return call;
        }
        if (operation == RuntimeOperation::Execute)
        {
            receipt.exit_status = static_cast<std::int32_t>(backend.exit_status);
            receipt.result_digest = ComputeRuntimeExecutionResultDigest(
                *receipt.exit_status, backend.stdout_data);
            call.result_output = backend.stdout_data;
            if (receipt.result_digest.empty() || call.result_output.size() > 2048)
            {
                call.error = RuntimeProviderError::ProviderRejected;
                return call;
            }
        }
    }
    const auto message = CanonicalReceiptMessage(receipt);
    if (message.empty() || !Sign(message, receipt.signature))
    {
        call.error = RuntimeProviderError::SignatureInvalid;
        return call;
    }
    call.error = RuntimeProviderError::Ok;
    call.receipt = std::move(receipt);
    return call;
}

} // namespace sovereign::workspace_runtime
