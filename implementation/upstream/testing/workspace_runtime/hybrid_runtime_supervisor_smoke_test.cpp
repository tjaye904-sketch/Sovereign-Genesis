#include "hybrid_runtime_supervisor.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include <openssl/evp.h>

using namespace sovereign::workspace_runtime;

namespace
{

std::string Digest(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    assert(file);
    EVP_MD_CTX* context = EVP_MD_CTX_new();
    assert(context != nullptr);
    assert(EVP_DigestInit_ex(context, EVP_sha256(), nullptr) == 1);
    char buffer[4096];
    while (file)
    {
        file.read(buffer, sizeof(buffer));
        if (file.gcount() > 0)
            assert(EVP_DigestUpdate(context, buffer, static_cast<std::size_t>(file.gcount())) == 1);
    }
    unsigned char hash[EVP_MAX_MD_SIZE]{};
    unsigned int size = 0;
    assert(EVP_DigestFinal_ex(context, hash, &size) == 1 && size == 32);
    EVP_MD_CTX_free(context);
    static constexpr char hex[] = "0123456789abcdef";
    std::string result = "sha256:";
    for (unsigned int i = 0; i < size; ++i)
    {
        result.push_back(hex[hash[i] >> 4]);
        result.push_back(hex[hash[i] & 0x0f]);
    }
    return result;
}

RuntimeOperationRequest Provision(std::string substrate, std::string digest)
{
    RuntimeOperationRequest request;
    request.payload = ProvisionRequest{"standard"};
    auto& context = request.context;
    context.request_id = "request-001";
    context.idempotency_key = "idempotency-001";
    context.core_nonce = "nonce-001";
    context.core_host_id = "core-host-001";
    context.workspace_id_hex = "0123456789abcdef0123456789abcdef";
    context.workspace_slug = "development";
    context.substrate = std::move(substrate);
    context.image_digest = std::move(digest);
    context.profile_digest = "sha256:" + std::string(64, 'b');
    context.policy_digest = "sha256:" + std::string(64, 'c');
    WorkspaceBackendDefinition definition;
    definition.workspace_slug = context.workspace_slug;
    definition.image_digest = context.image_digest;
    definition.cpu_limit = 2;
    definition.memory_limit_mb = 2048;
    definition.process_limit = context.substrate == "vm" ? 0 : 128;
    context.resource_policy_digest = ComputeBackendResourcePolicyDigest(definition, context.substrate);
    context.isolation_policy_digest = ComputeBackendIsolationPolicyDigest(context.substrate);
    context.issued_at_unix = 100;
    context.expires_at_unix = 200;
    context.authorization.owner_decision_id = "owner-decision-1";
    context.authorization.capability_decision_id = "capability-decision-1";
    context.authorization.authorization_digest = "sha256:" + std::string(64, 'f');
    context.request_payload_digest = ComputeRuntimeRequestPayloadDigest(request.payload);
    return request;
}

class TestWorkspaceStorageSecurityProvider final : public sovereign::platform::WorkspaceStorageSecurityProvider
{
public:
    std::expected<void, sovereign::platform::WorkspaceStorageSecurityError> EnsurePrivateDirectory(
        const std::filesystem::path& path) const noexcept override
    {
        try
        {
            std::error_code ec;
            std::filesystem::create_directories(path, ec);
            if (ec) return std::unexpected(sovereign::platform::WorkspaceStorageSecurityError::Unavailable);
            std::filesystem::permissions(path, std::filesystem::perms::owner_all,
                std::filesystem::perm_options::replace, ec);
            if (ec) return std::unexpected(sovereign::platform::WorkspaceStorageSecurityError::Unavailable);
            return {};
        }
        catch (...)
        {
            return std::unexpected(sovereign::platform::WorkspaceStorageSecurityError::Unavailable);
        }
    }

    std::expected<sovereign::platform::WorkspaceStorageVolumeInfo, sovereign::platform::WorkspaceStorageSecurityError>
    InspectEncryptedWorkspaceVolume(const std::filesystem::path&, std::uint32_t) const noexcept override
    {
        return std::unexpected(sovereign::platform::WorkspaceStorageSecurityError::NotMounted);
    }
};

} // namespace

int main()
{
    const auto root = std::filesystem::temp_directory_path() / "sovereign-hybrid-runtime-supervisor-test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);
    assert(!ec);
    assert(::setenv("SOVEREIGN_PODMAN_CGROUP_PARENT",
        "/test/sovereign-daemon.service/sovereign-workspaces", 1) == 0);

    const auto base_image = root / "base.qcow2";
    {
        std::ofstream image(base_image, std::ios::binary);
        image << "test-qcow2-base-image-bytes";
    }
    const auto vm_digest = Digest(base_image);
    const std::string container_digest = "sha256:" + std::string(64, 'a');

    std::vector<std::vector<std::string>> calls;
    std::vector<sovereign::platform::ProcessOptions> call_options;
    std::string podman_state = "created";
    RuntimeCommandRunner runner = [&](const std::vector<std::string>& argv, const sovereign::platform::ProcessOptions& options) {
        calls.push_back(argv);
        call_options.push_back(options);
        sovereign::platform::ProcessResult result;
        result.started = true;
        result.exit_code = 0;
        if (argv.size() >= 4 && argv[1] == "info" && argv[2] == "--format")
            result.stdout_data = "true\n";
        else if (argv.size() >= 4 && argv[1] == "-c" && argv[3] == "capabilities")
            result.stdout_data = "<capabilities><guest><arch name='x86_64'><domain type='kvm'></domain></arch></guest></capabilities>";
        else if (argv.size() >= 5 && argv[1] == "-c" && argv[3] == "domstate")
            result.stdout_data = "shut off\n";
        else if (argv.size() >= 2 && argv[1] == "create")
        {
            podman_state = "created";
            result.stdout_data = "created\n";
        }
        else if (argv.size() >= 2 && argv[1] == "start")
        {
            podman_state = "running";
            result.stdout_data = "started\n";
        }
        else if (argv.size() >= 2 && argv[1] == "stop")
        {
            podman_state = "exited";
            result.stdout_data = "stopped\n";
        }
        else if (argv.size() >= 2 && argv[1] == "exec")
        {
            if (std::find(argv.begin(), argv.end(), "false") != argv.end())
            {
                result.exit_code = 7;
                result.stdout_data = "command failed\n";
            }
            else
                result.stdout_data = "workspace-execute-ok\n";
        }
        else if (argv.size() >= 2 && argv[1] == "inspect")
        {
            if (argv.size() > 3 && argv[3].find("State.Status") != std::string::npos)
                result.stdout_data = podman_state + "\n";
            else
                result.stdout_data = "/test/sovereign-daemon.service/sovereign-workspaces|none|true|128|2147483648|2000000000|[\"CAP_CHOWN\",\"CAP_DAC_OVERRIDE\",\"CAP_FOWNER\",\"CAP_FSETID\",\"CAP_KILL\",\"CAP_NET_BIND_SERVICE\",\"CAP_SETFCAP\",\"CAP_SETGID\",\"CAP_SETPCAP\",\"CAP_SETUID\",\"CAP_SYS_CHROOT\"]|[\"no-new-privileges\"]|private|[{\"Source\":\"" +
                    (root / "workspaces" / "development").string() +
                    "\",\"Destination\":\"/workspace/data\",\"RW\":true}]|{\"/tmp\":\"rw,noexec,nosuid,size=64m\"}";
        }
        else if (argv.size() >= 5 && argv[1] == "-c" && argv[3] == "dumpxml")
        {
            const auto path = root / "workspaces" / "infrastructure" / (argv[4] + ".xml");
            std::ifstream domain(path);
            result.stdout_data.assign(std::istreambuf_iterator<char>(domain), std::istreambuf_iterator<char>());
        }
        else
            result.stdout_data = "created\n";
        return result;
    };

    HybridRuntimeSupervisorConfig config;
    config.data_root = root / "workspaces";
    config.workspaces.emplace("development", WorkspaceBackendDefinition{
        "development", container_digest, "registry.example/sovereign/dev@" + container_digest,
        {}, 2, 2048, 128});
    config.workspaces.emplace("infrastructure", WorkspaceBackendDefinition{
        "infrastructure", vm_digest, {}, base_image, 2, 2048, 0});
    auto storage_provider = std::make_shared<TestWorkspaceStorageSecurityProvider>();
    HybridRuntimeSupervisor supervisor(config, runner, storage_provider);

    auto secure_config = config;
    secure_config.data_root = root / "secure-workspaces";
    secure_config.require_workspace_data_mounts = true;
    HybridRuntimeSupervisor secure_supervisor(secure_config, runner, storage_provider);
    const auto secure_call_count = calls.size();
    const auto unmounted_volume = secure_supervisor.Execute(Provision("container", container_digest));
    assert(!unmounted_volume.Ok());
    assert(unmounted_volume.detail_code == "workspace_data_volume_not_ready");
    assert(calls.size() == secure_call_count + 1);
    assert(calls.back().size() > 1 && calls.back()[1] == "info");
    assert(!std::filesystem::exists(secure_config.data_root / "development"));

    auto secure_container_start = Provision("container", container_digest);
    secure_container_start.payload = StartRequest{};
    secure_container_start.context.request_id = "request-container-start";
    secure_container_start.context.idempotency_key = "idempotency-container-start";
    secure_container_start.context.runtime_instance_id = "sov-development-g1";
    secure_container_start.context.instance_generation = 1;
    secure_container_start.context.request_payload_digest = ComputeRuntimeRequestPayloadDigest(secure_container_start.payload);
    const auto container_start_call_count = calls.size();
    const auto unmounted_container_start = secure_supervisor.Execute(secure_container_start);
    assert(!unmounted_container_start.Ok());
    assert(unmounted_container_start.detail_code == "workspace_data_volume_not_ready");
    assert(calls.size() == container_start_call_count + 1);
    assert(calls.back().size() > 1 && calls.back()[1] == "info");

    auto secure_container_restart = secure_container_start;
    secure_container_restart.payload = RestartRequest{};
    secure_container_restart.context.request_id = "request-container-restart";
    secure_container_restart.context.idempotency_key = "idempotency-container-restart";
    secure_container_restart.context.request_payload_digest = ComputeRuntimeRequestPayloadDigest(secure_container_restart.payload);
    const auto container_restart_call_count = calls.size();
    const auto unmounted_container_restart = secure_supervisor.Execute(secure_container_restart);
    assert(!unmounted_container_restart.Ok());
    assert(unmounted_container_restart.detail_code == "workspace_data_volume_not_ready");
    assert(calls.size() == container_restart_call_count + 1);
    assert(calls.back().size() > 1 && calls.back()[1] == "info");

    auto secure_container_execute = secure_container_start;
    ExecuteRequest execute_payload;
    execute_payload.task_id = "task-1";
    execute_payload.capability_id = "workspace.runtime.execute";
    execute_payload.working_directory_relative = "workspace";
    execute_payload.arguments = {"true"};
    execute_payload.timeout_ms = 1000;
    execute_payload.task_digest = ComputeRuntimeExecutionTaskDigest(execute_payload.task_id,
        execute_payload.capability_id, execute_payload.working_directory_relative,
        execute_payload.arguments, execute_payload.timeout_ms);
    secure_container_execute.payload = execute_payload;
    secure_container_execute.context.request_id = "request-container-execute";
    secure_container_execute.context.idempotency_key = "idempotency-container-execute";
    secure_container_execute.context.request_payload_digest = ComputeRuntimeRequestPayloadDigest(secure_container_execute.payload);
    const auto container_execute_call_count = calls.size();
    const auto unmounted_container_execute = secure_supervisor.Execute(secure_container_execute);
    assert(!unmounted_container_execute.Ok());
    assert(unmounted_container_execute.detail_code == "workspace_data_volume_not_ready");
    assert(calls.size() == container_execute_call_count + 1);
    assert(calls.back().size() > 1 && calls.back()[1] == "info");

    const auto secure_kvm_call_count = calls.size();
    auto secure_kvm_request = Provision("vm", vm_digest);
    secure_kvm_request.context.workspace_slug = "infrastructure";
    const auto unmounted_kvm_volume = secure_supervisor.Execute(secure_kvm_request);
    assert(!unmounted_kvm_volume.Ok());
    assert(unmounted_kvm_volume.detail_code == "workspace_data_volume_not_ready");
    assert(calls.size() == secure_kvm_call_count);
    assert(!std::filesystem::exists(secure_config.data_root / "infrastructure"));

    auto secure_kvm_start = secure_kvm_request;
    secure_kvm_start.payload = StartRequest{};
    secure_kvm_start.context.request_id = "request-kvm-start";
    secure_kvm_start.context.idempotency_key = "idempotency-kvm-start";
    secure_kvm_start.context.runtime_instance_id = "sov-infrastructure-g1";
    secure_kvm_start.context.instance_generation = 1;
    secure_kvm_start.context.request_payload_digest = ComputeRuntimeRequestPayloadDigest(secure_kvm_start.payload);
    const auto unmounted_kvm_start = secure_supervisor.Execute(secure_kvm_start);
    assert(!unmounted_kvm_start.Ok());
    assert(unmounted_kvm_start.detail_code == "workspace_data_volume_not_ready");
    assert(calls.size() == secure_kvm_call_count);

    auto secure_kvm_restart = secure_kvm_start;
    secure_kvm_restart.payload = RestartRequest{};
    secure_kvm_restart.context.request_id = "request-kvm-restart";
    secure_kvm_restart.context.idempotency_key = "idempotency-kvm-restart";
    secure_kvm_restart.context.request_payload_digest = ComputeRuntimeRequestPayloadDigest(secure_kvm_restart.payload);
    const auto unmounted_kvm_restart = secure_supervisor.Execute(secure_kvm_restart);
    assert(!unmounted_kvm_restart.Ok());
    assert(unmounted_kvm_restart.detail_code == "workspace_data_volume_not_ready");
    assert(calls.size() == secure_kvm_call_count);

    assert(HybridRuntimeSupervisor::IsSupportedSubstrate("container"));
    assert(HybridRuntimeSupervisor::IsSupportedSubstrate("sandbox"));
    assert(HybridRuntimeSupervisor::IsSupportedSubstrate("vm"));
    assert(!HybridRuntimeSupervisor::IsSupportedSubstrate("host"));

    auto container_request = Provision("container", container_digest);
    auto container_result = supervisor.Execute(container_request);
    assert(container_result.Ok());
    assert(container_result.state == RuntimeInstanceState::Created);
    assert(container_result.runtime_instance_id == "sov-development-g1");
    assert(calls.size() >= 4); // rootless attestation, create, state and applied-policy inspection
    const auto create_call = std::find_if(calls.begin(), calls.end(), [](const auto& argv) {
        return argv.size() > 1 && argv[1] == "create";
    });
    assert(create_call != calls.end());
    assert(std::find(create_call->begin(), create_call->end(), "--cgroup-parent=/test/sovereign-daemon.service/sovereign-workspaces") != create_call->end());
    const auto& create = *create_call;
    assert(std::find(create.begin(), create.end(), "/proc/sys:rw,noexec,nosuid,size=64k") == create.end());
    assert(std::find(create.begin(), create.end(), "/tmp:rw,noexec,nosuid,size=64m") != create.end());
    assert(create.front() == "podman");
    assert(std::find(create.begin(), create.end(), "--network=none") != create.end());
    assert(std::find(create.begin(), create.end(), "--read-only") != create.end());
    assert(std::find(create.begin(), create.end(), "--cap-drop=ALL") != create.end());
    assert(std::find(create.begin(), create.end(), "--pids-limit") != create.end());
    assert(std::find(create.begin(), create.end(), "sh") == create.end());
    assert(std::find(create.begin(), create.end(), "--init") != create.end());
    assert(std::find(create.begin(), create.end(), "sleep") == create.end());
    assert(std::find(create.begin(), create.end(), "infinity") == create.end());

    auto start_request = container_request;
    start_request.context.instance_generation = 1;
    start_request.context.runtime_instance_id = "sov-development-g1";
    start_request.payload = StartRequest{};
    start_request.context.request_payload_digest = ComputeRuntimeRequestPayloadDigest(start_request.payload);
    auto start_result = supervisor.Execute(start_request);
    assert(start_result.Ok() && start_result.state == RuntimeInstanceState::Running);
    auto execute_request = start_request;
    execute_request.payload = ExecuteRequest{
        "smoke-task", ComputeRuntimeExecutionTaskDigest(
            "smoke-task", "workspace.runtime.execute", "build", {"python3", "--version"}, 5000),
        "workspace.runtime.execute", "build", {"python3", "--version"}, 5000};
    execute_request.context.request_payload_digest = ComputeRuntimeRequestPayloadDigest(execute_request.payload);
    const auto execute_result = supervisor.Execute(execute_request);
    assert(execute_result.Ok() && execute_result.outcome == RuntimeOutcome::Succeeded);
    assert(execute_result.exit_status == 0 && execute_result.stdout_data == "workspace-execute-ok\n");
    assert(!calls.empty() && calls.back().size() > 2 && calls.back()[1] == "exec");
    assert(std::find(calls.back().begin(), calls.back().end(), "--user") != calls.back().end());
    assert(call_options.back().capture_stdout && call_options.back().timeout == std::chrono::milliseconds(5000));
    assert(call_options.back().max_stdout_bytes == 2048);

    auto nonzero_execute_request = execute_request;
    nonzero_execute_request.payload = ExecuteRequest{
        "smoke-task-nonzero", ComputeRuntimeExecutionTaskDigest(
            "smoke-task-nonzero", "workspace.runtime.execute", "build", {"false"}, 5000),
        "workspace.runtime.execute", "build", {"false"}, 5000};
    nonzero_execute_request.context.request_payload_digest =
        ComputeRuntimeRequestPayloadDigest(nonzero_execute_request.payload);
    const auto nonzero_execute_result = supervisor.Execute(nonzero_execute_request);
    assert(nonzero_execute_result.Ok() && nonzero_execute_result.outcome == RuntimeOutcome::Failed);
    assert(nonzero_execute_result.exit_status == 7 &&
        nonzero_execute_result.stdout_data == "command failed\n");

    auto stop_request = start_request;
    stop_request.payload = StopRequest{};
    stop_request.context.request_payload_digest = ComputeRuntimeRequestPayloadDigest(stop_request.payload);
    auto stop_result = supervisor.Execute(stop_request);
    assert(stop_result.Ok() && stop_result.state == RuntimeInstanceState::Stopped);

    auto bad_digest = Provision("container", "sha256:" + std::string(64, '9'));
    assert(supervisor.Execute(bad_digest).error == RuntimeProviderError::ProviderDescriptorMismatch);

    auto vm_request = Provision("vm", vm_digest);
    vm_request.context.workspace_slug = "infrastructure";
    vm_request.context.request_payload_digest = ComputeRuntimeRequestPayloadDigest(vm_request.payload);
    auto vm_result = supervisor.Execute(vm_request);
    assert(vm_result.Ok());
    assert(vm_result.runtime_instance_id == "sov-infrastructure-g1");
    assert(std::any_of(calls.begin(), calls.end(), [](const auto& argv) {
        return !argv.empty() && argv.front() == "qemu-img";
    }));
    assert(std::any_of(calls.begin(), calls.end(), [](const auto& argv) {
        return argv.size() > 3 && argv.front() == "virsh" && argv[3] == "define";
    }));
    const auto xml_path = config.data_root / "infrastructure" / "sov-infrastructure-g1.xml";
    std::ifstream xml_file(xml_path);
    const std::string xml((std::istreambuf_iterator<char>(xml_file)), std::istreambuf_iterator<char>());
    assert(xml.find("<domain type='kvm'>") != std::string::npos);
    assert(xml.find("<vcpu placement='static'>2</vcpu>") != std::string::npos);
    assert(xml.find("<memory unit='MiB'>2048</memory>") != std::string::npos);
    assert(xml.find("<interface") == std::string::npos); // no implicit network attachment

    auto unsupported = Provision("host", container_digest);
    unsupported.context.resource_policy_digest = "sha256:" + std::string(64, 'd');
    unsupported.context.isolation_policy_digest = "sha256:" + std::string(64, 'e');
    assert(supervisor.Execute(unsupported).error == RuntimeProviderError::UnsupportedOperation);

    auto mismatch_id = container_request;
    mismatch_id.context.instance_generation = 3;
    mismatch_id.context.runtime_instance_id = "sov-development-g1";
    mismatch_id.payload = StartRequest{};
    mismatch_id.context.request_payload_digest = ComputeRuntimeRequestPayloadDigest(mismatch_id.payload);
    assert(supervisor.Execute(mismatch_id).error == RuntimeProviderError::InvalidRequest);

    // Exercise the real signed provider adapter over the same isolated command runner.
    EVP_PKEY_CTX* key_context = EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, nullptr);
    assert(key_context != nullptr);
    EVP_PKEY* raw_key = nullptr;
    assert(EVP_PKEY_keygen_init(key_context) == 1 && EVP_PKEY_keygen(key_context, &raw_key) == 1);
    EVP_PKEY_CTX_free(key_context);
    ProviderSigningIdentity identity;
    identity.key_id = "hybrid-provider-key-1";
    std::array<std::uint8_t, 32> public_key{};
    std::size_t private_size = identity.ed25519_private_key.size();
    std::size_t public_size = public_key.size();
    assert(EVP_PKEY_get_raw_private_key(raw_key, identity.ed25519_private_key.data(), &private_size) == 1);
    assert(EVP_PKEY_get_raw_public_key(raw_key, public_key.data(), &public_size) == 1);
    EVP_PKEY_free(raw_key);
    assert(private_size == 32 && public_size == 32);
    const auto signing_key_id = identity.key_id;

    HybridWorkspaceRuntimeProvider provider(HybridRuntimeSupervisor(config, runner), std::move(identity));
    const auto descriptor = provider.InspectProvider();
    ProviderHandshakeChallenge challenge;
    const auto now = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
    challenge.challenge_id = "challenge-1";
    challenge.session_id = "session-1";
    challenge.session_nonce = std::string(64, '1');
    challenge.core_host_id = "core-host-001";
    challenge.provider_id = descriptor.provider_id;
    challenge.provider_version = descriptor.provider_version;
    challenge.protocol_version = descriptor.protocol_version;
    challenge.descriptor_digest = ProviderDescriptorDigest(descriptor);
    challenge.issued_at_unix = now;
    challenge.expires_at_unix = now + 300;
    const auto response = provider.Handshake(challenge);
    assert(response.signing_key_id == signing_key_id);
    const auto handshake_message = CanonicalProviderHandshakeMessage(challenge, response);
    EVP_PKEY* verify_key = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr,
        public_key.data(), public_key.size());
    EVP_MD_CTX* verify_context = EVP_MD_CTX_new();
    assert(verify_key != nullptr && verify_context != nullptr);
    assert(EVP_DigestVerifyInit(verify_context, nullptr, nullptr, nullptr, verify_key) == 1);
    assert(EVP_DigestVerify(verify_context, response.signature.data(), response.signature.size(),
        reinterpret_cast<const unsigned char*>(handshake_message.data()), handshake_message.size()) == 1);
    EVP_MD_CTX_free(verify_context);
    EVP_PKEY_free(verify_key);

    ProviderSession session;
    session.provider_id = descriptor.provider_id;
    session.provider_version = descriptor.provider_version;
    session.core_host_id = challenge.core_host_id;
    session.session_id = challenge.session_id;
    session.session_nonce = challenge.session_nonce;
    session.signing_key_id = signing_key_id;
    session.issued_at_unix = now;
    session.expires_at_unix = now + 300;
    auto signed_request = Provision("container", container_digest);
    signed_request.context.issued_at_unix = now;
    signed_request.context.expires_at_unix = now + 120;
    const auto signed_call = provider.Submit(session, signed_request);
    assert(signed_call.Ok());
    assert(signed_call.receipt.provider_id == descriptor.provider_id);
    assert(signed_call.receipt.operation == RuntimeOperation::Provision);
    assert(signed_call.receipt.instance_generation == 1);
    assert(signed_call.receipt.runtime_instance_id == "sov-development-g1");
    auto provider_start = signed_request;
    provider_start.context.runtime_instance_id = signed_call.receipt.runtime_instance_id;
    provider_start.context.instance_generation = signed_call.receipt.instance_generation;
    provider_start.payload = StartRequest{};
    provider_start.context.request_payload_digest = ComputeRuntimeRequestPayloadDigest(provider_start.payload);
    const auto provider_start_call = provider.Submit(session, provider_start);
    assert(provider_start_call.Ok());

    auto provider_execute = provider_start;
    provider_execute.payload = ExecuteRequest{
        "provider-task", ComputeRuntimeExecutionTaskDigest(
            "provider-task", "workspace.runtime.execute", "build", {"python3", "--version"}, 5000),
        "workspace.runtime.execute", "build", {"python3", "--version"}, 5000};
    provider_execute.context.request_payload_digest = ComputeRuntimeRequestPayloadDigest(provider_execute.payload);
    const auto provider_execute_call = provider.Submit(session, provider_execute);
    assert(provider_execute_call.Ok());
    assert(provider_execute_call.receipt.exit_status == 0);
    assert(provider_execute_call.result_output == "workspace-execute-ok\n");
    assert(provider_execute_call.receipt.result_digest ==
        ComputeRuntimeExecutionResultDigest(*provider_execute_call.receipt.exit_status, provider_execute_call.result_output));
    const auto receipt_message = CanonicalReceiptMessage(signed_call.receipt);
    verify_key = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, public_key.data(), public_key.size());
    verify_context = EVP_MD_CTX_new();
    assert(verify_key != nullptr && verify_context != nullptr);
    assert(EVP_DigestVerifyInit(verify_context, nullptr, nullptr, nullptr, verify_key) == 1);
    assert(EVP_DigestVerify(verify_context, signed_call.receipt.signature.data(),
        signed_call.receipt.signature.size(), reinterpret_cast<const unsigned char*>(receipt_message.data()),
        receipt_message.size()) == 1);
    EVP_MD_CTX_free(verify_context);
    EVP_PKEY_free(verify_key);

    std::filesystem::remove_all(root, ec);
    return 0;
}
