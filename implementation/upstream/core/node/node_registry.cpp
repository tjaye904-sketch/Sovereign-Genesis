#include "node_registry.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <chrono>
#include <fcntl.h>
#include <fstream>
#include <netdb.h>
#include <sstream>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

namespace sovereign::node
{
namespace
{

std::string Esc(const std::string& s)
{
    std::string o;
    for (char c : s)
    {
        if (c == '|' || c == '\\' || c == '\n' || c == ',')
        {
            o.push_back('\\');
            if (c == '\n')
                o.push_back('n');
            else
                o.push_back(c);
        }
        else
            o.push_back(c);
    }
    return o;
}

std::string Unesc(const std::string& s)
{
    std::string o;
    for (std::size_t i = 0; i < s.size(); ++i)
    {
        if (s[i] == '\\' && i + 1 < s.size())
        {
            ++i;
            o.push_back(s[i] == 'n' ? '\n' : s[i]);
        }
        else
            o.push_back(s[i]);
    }
    return o;
}

std::vector<std::string> SplitPipe(const std::string& line)
{
    std::vector<std::string> p;
    std::string cur;
    for (std::size_t i = 0; i < line.size(); ++i)
    {
        if (line[i] == '\\' && i + 1 < line.size())
        {
            cur.push_back(line[i++]);
            cur.push_back(line[i]);
        }
        else if (line[i] == '|')
        {
            p.push_back(Unesc(cur));
            cur.clear();
        }
        else
            cur.push_back(line[i]);
    }
    p.push_back(Unesc(cur));
    return p;
}

const std::vector<std::string>& KnownWorkspaceBlueprints()
{
    static const std::vector<std::string> slugs{
        "development", "knowledge", "business", "finance", "life-management",
        "health", "research", "security", "infrastructure", "automation",
        "robotics", "communications", "creative", "intelligence", "governance",
        "federation"};
    return slugs;
}

bool IsKnownWorkspaceBlueprint(const std::string& slug)
{
    const auto& slugs = KnownWorkspaceBlueprints();
    for (const auto& known : slugs)
        if (known == slug)
            return true;
    return false;
}

bool TcpProbe(const std::string& host, std::uint16_t port, int timeout_ms = 80)
{
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* results = nullptr;
    if (::getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &results) != 0 ||
        results == nullptr)
        return false;

    bool connected = false;
    for (auto* result = results; result != nullptr && !connected; result = result->ai_next)
    {
        const int fd = ::socket(result->ai_family, result->ai_socktype, result->ai_protocol);
        if (fd < 0)
            continue;
        const int flags = ::fcntl(fd, F_GETFL, 0);
        if (flags >= 0)
            (void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        if (::connect(fd, result->ai_addr, result->ai_addrlen) == 0)
            connected = true;
        else
        {
            fd_set writable;
            FD_ZERO(&writable);
            FD_SET(fd, &writable);
            timeval timeout{0, timeout_ms * 1000};
            int socket_error = 0;
            socklen_t error_size = sizeof(socket_error);
            if (::select(fd + 1, nullptr, &writable, nullptr, &timeout) > 0 &&
                ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &socket_error, &error_size) == 0 &&
                socket_error == 0)
                connected = true;
        }
        (void)::close(fd);
    }
    ::freeaddrinfo(results);
    return connected;
}

LocalNodeContract DefaultWorkspaceNodeContract(const std::string& slug)
{
    struct Selection
    {
        const char* workspace;
        const char* os;
        const char* version;
        LocalNodeKind substrate;
    };
    static const Selection selections[] = {
        {"development", kNixos2611OperatingSystemOption,
         kNixos2611OperatingSystemVersion, LocalNodeKind::Container},
        {"knowledge", "debian", "13.8", LocalNodeKind::Container},
        {"business", "ubuntu", "24.04.5", LocalNodeKind::Container},
        {"finance", kNixos2611OperatingSystemOption,
         kNixos2611OperatingSystemVersion, LocalNodeKind::Sandbox},
        {"life-management", "ubuntu", "24.04.5", LocalNodeKind::Container},
        {"health", "fedora", "45", LocalNodeKind::VM},
        {"research", "debian", "13.8", LocalNodeKind::Container},
        {"security", kNixos2611OperatingSystemOption,
         kNixos2611OperatingSystemVersion, LocalNodeKind::VM},
        {"infrastructure", kNixos2611OperatingSystemOption,
         kNixos2611OperatingSystemVersion, LocalNodeKind::VM},
        {"automation", "debian", "13.8", LocalNodeKind::Sandbox},
        {"robotics", "ubuntu", "24.04.5", LocalNodeKind::Container},
        {"communications", "fedora", "45", LocalNodeKind::Container},
        {"creative", "ubuntu", "24.04.5", LocalNodeKind::Container},
        {"intelligence", kNixos2611OperatingSystemOption,
         kNixos2611OperatingSystemVersion, LocalNodeKind::VM},
        {"governance", "debian", "13.8", LocalNodeKind::Sandbox},
        {"federation", kNixos2611OperatingSystemOption,
         kNixos2611OperatingSystemVersion, LocalNodeKind::Container},
    };

    LocalNodeContract contract;
    contract.workspace_slug = slug;
    contract.profile_path = "profiles/" + slug;
    contract.data_dir = "data/" + slug;
    contract.tools_profile = "tools/" + slug;
    contract.environment_profile = "environments/" + slug;
    contract.migration_source = "single-machine";
    contract.storage_identity = "workspace-" + slug;
    for (const auto& selection : selections)
    {
        if (slug == selection.workspace)
        {
            contract.operating_system = selection.os;
            contract.os_version = selection.version;
            contract.kind = selection.substrate;
            contract.substrate = KindName(selection.substrate);
            return contract;
        }
    }
    return contract;
}

bool IsContractAbsent(const LocalNodeContract& contract)
{
    return contract.workspace_slug.empty() && contract.profile_path.empty() &&
           contract.data_dir.empty() && contract.kind == LocalNodeKind::Container &&
           contract.network_none && !contract.authority &&
           contract.operating_system.empty() && contract.os_version.empty() &&
           contract.substrate.empty() && contract.tools_profile.empty() &&
           contract.environment_profile.empty() &&
           contract.migration_state == WorkspaceMigrationState::Local &&
           contract.migration_source.empty() && contract.migration_target.empty() &&
           contract.storage_identity.empty();
}

std::string LocalNodeContractEventDetail(
    const std::string& workspace,
    const LocalNodeContract& contract)
{
    return "workspace=" + workspace +
           " local_kind=" + KindName(contract.kind) +
           " profile_dir=" + contract.profile_path +
           " data_dir=" + contract.data_dir +
           " os=" + contract.operating_system + ":" + contract.os_version +
           " substrate=" + contract.substrate +
           " tools=" + contract.tools_profile +
           " environment=" + contract.environment_profile +
           " network_none=" + (contract.network_none ? "true" : "false") +
           " authority=" + (contract.authority ? "true" : "false");
}

} // namespace

std::string NodeRegistry::IdHex(const NodeId& id)
{
    static constexpr char k[] = "0123456789abcdef";
    std::string o(32, '0');
    for (std::size_t i = 0; i < 16; ++i)
    {
        o[i * 2] = k[(id[i] >> 4) & 0xF];
        o[i * 2 + 1] = k[id[i] & 0xF];
    }
    return o;
}

bool NodeRegistry::IdFromHex(const std::string& h, NodeId& out)
{
    if (h.size() != 32)
        return false;
    auto n = [](char c) -> int {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        if (c >= 'A' && c <= 'F')
            return c - 'A' + 10;
        return -1;
    };
    for (std::size_t i = 0; i < 16; ++i)
    {
        int hi = n(h[i * 2]), lo = n(h[i * 2 + 1]);
        if (hi < 0 || lo < 0)
            return false;
        out[i] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    return true;
}

NodeRegistry::NodeRegistry(
    common::SecureRandomBytesProvider random_bytes_provider,
    std::shared_ptr<const platform::HostResourceProvider> host_resource_provider,
    std::shared_ptr<const platform::HostIdentityProvider> host_identity_provider)
    : random_bytes_provider_(random_bytes_provider)
    , host_resource_provider_(host_resource_provider
          ? std::move(host_resource_provider)
          : platform::CreateNativeHostResourceProvider())
    , host_identity_provider_(host_identity_provider
          ? std::move(host_identity_provider)
          : platform::CreateNativeHostIdentityProvider())
{
}

Result<NodeId> NodeRegistry::NewId() const
{
    Result<NodeId> result;
    if (!common::FillSecureRandomBytes(result.value, random_bytes_provider_))
    {
        result.error = NodeError::EntropyUnavailable;
    }
    return result;
}

std::uint64_t NodeRegistry::Now()
{
    using namespace std::chrono;
    return static_cast<std::uint64_t>(
        duration_cast<seconds>(system_clock::now().time_since_epoch()).count());
}

NodeError NodeRegistry::Open(const std::filesystem::path& data_root)
{
    std::lock_guard lock(mutex_);
    dir_ = data_root / "node";
    std::error_code ec;
    std::filesystem::create_directories(dir_, ec);
    if (ec)
        return NodeError::StorageFailure;
    open_ = true;
    return Load();
}

void NodeRegistry::Close() noexcept
{
    std::lock_guard lock(mutex_);
    if (open_)
        static_cast<void>(Save());
    open_ = false;
}

NodeError NodeRegistry::Load()
{
    nodes_.clear();
    events_.clear();
    core_promotion_ = CorePromotionMetadata{};
    {
        std::ifstream in(dir_ / "nodes.dat");
        std::string line;
        while (in && std::getline(in, line))
        {
            if (line.empty())
                continue;
            auto p = SplitPipe(line);
            if (p.size() < 7)
                continue;
            NodeRecord n;
            if (!IdFromHex(p[0], n.id))
                continue;
            n.name = p[1];
            n.kind = static_cast<NodeKind>(std::stoi(p[2]));
            n.health = static_cast<NodeHealth>(std::stoi(p[3]));
            n.last_heartbeat_unix = std::stoull(p[4]);
            n.endpoint = p[5];
            n.workspace_name = p[6];
            if (p.size() >= 8 && !p[7].empty())
            {
                std::stringstream ss(p[7]);
                std::string cap;
                while (std::getline(ss, cap, ','))
                {
                    if (!cap.empty())
                        n.capabilities.push_back(Unesc(cap));
                }
            }
            if (p.size() >= 14)
            {
                n.contract.kind = static_cast<LocalNodeKind>(std::stoi(p[8]));
                n.contract.workspace_slug = p[9];
                n.contract.profile_path = p[10];
                n.contract.data_dir = p[11];
                n.contract.network_none = p[12] == "1";
                n.contract.authority = p[13] == "1";
                if (p.size() >= 19)
                {
                    n.contract.operating_system = p[14];
                    n.contract.os_version = p[15];
                    n.contract.substrate = p[16];
                    n.contract.tools_profile = p[17];
                    n.contract.environment_profile = p[18];
                }
                if (p.size() >= 24)
                {
                    n.contract.migration_state =
                        static_cast<WorkspaceMigrationState>(std::stoi(p[19]));
                    n.contract.migration_source = p[20];
                    n.contract.migration_target = p[21];
                    n.contract.storage_identity = p[22];
                    n.hosts_federation_core = p[23] == "1";
                }
                else if (!n.contract.workspace_slug.empty())
                {
                    const auto defaults =
                        DefaultWorkspaceNodeContract(n.contract.workspace_slug);
                    if (p.size() < 19)
                    {
                        n.contract.operating_system = defaults.operating_system;
                        n.contract.os_version = defaults.os_version;
                        n.contract.substrate = defaults.substrate;
                        n.contract.tools_profile = defaults.tools_profile;
                        n.contract.environment_profile = defaults.environment_profile;
                        n.contract.profile_path = defaults.profile_path;
                        n.contract.data_dir = defaults.data_dir;
                        n.contract.kind = defaults.kind;
                    }
                    n.contract.migration_state = defaults.migration_state;
                    n.contract.migration_source = defaults.migration_source;
                    n.contract.migration_target = defaults.migration_target;
                    n.contract.storage_identity = defaults.storage_identity;
                }
            }
            nodes_.push_back(std::move(n));
        }
    }
    {
        std::ifstream in(dir_ / "events.dat");
        std::string line;
        while (in && std::getline(in, line))
        {
            if (!line.empty())
                events_.push_back(line);
        }
    }
    {
        std::ifstream in(dir_ / "core-promotion.dat");
        std::string line;
        if (in && std::getline(in, line) && !line.empty())
        {
            const auto fields = SplitPipe(line);
            if (fields.size() >= 6)
            {
                core_promotion_.state =
                    static_cast<CorePromotionState>(std::stoi(fields[0]));
                core_promotion_.source_location = fields[1];
                core_promotion_.target_node = fields[2];
                core_promotion_.continuity_identity = fields[3];
                core_promotion_.identity_continuity = fields[4] == "1";
                core_promotion_.governance_continuity = fields[5] == "1";
            }
        }
    }
    // Legacy DedicatedFederationNode was a registry-only success flag. No
    // runtime attestation exists in this build, so downgrade it to a plan.
    if (core_promotion_.state == CorePromotionState::DedicatedFederationNode)
    {
        core_promotion_.state = CorePromotionState::PromotionPlanned;
        for (auto& node : nodes_)
        {
            if (node.name == core_promotion_.target_node)
                node.hosts_federation_core = false;
        }
        events_.push_back(std::to_string(Now()) +
                          " core.promotion.downgraded reason=runtime_attestation_unavailable");
        if (Save() != NodeError::Ok)
            return NodeError::StorageFailure;
    }
    return NodeError::Ok;
}

NodeError NodeRegistry::Save() const
{
    {
        std::ofstream out(dir_ / "nodes.dat", std::ios::trunc);
        if (!out)
            return NodeError::StorageFailure;
        for (const auto& n : nodes_)
        {
            std::string caps;
            for (std::size_t i = 0; i < n.capabilities.size(); ++i)
            {
                if (i)
                    caps.push_back(',');
                caps += Esc(n.capabilities[i]);
            }
            out << IdHex(n.id) << '|' << Esc(n.name) << '|'
                << static_cast<int>(n.kind) << '|' << static_cast<int>(n.health) << '|'
                << n.last_heartbeat_unix << '|' << Esc(n.endpoint) << '|'
                << Esc(n.workspace_name) << '|' << caps << '|'
                << static_cast<int>(n.contract.kind) << '|'
                << Esc(n.contract.workspace_slug) << '|'
                << Esc(n.contract.profile_path) << '|'
                << Esc(n.contract.data_dir) << '|'
                << (n.contract.network_none ? 1 : 0) << '|'
                << (n.contract.authority ? 1 : 0) << '|'
                << Esc(n.contract.operating_system) << '|'
                << Esc(n.contract.os_version) << '|'
                << Esc(n.contract.substrate) << '|'
                << Esc(n.contract.tools_profile) << '|'
                << Esc(n.contract.environment_profile) << '|'
                << static_cast<int>(n.contract.migration_state) << '|'
                << Esc(n.contract.migration_source) << '|'
                << Esc(n.contract.migration_target) << '|'
                << Esc(n.contract.storage_identity) << '|'
                << (n.hosts_federation_core ? 1 : 0) << '\n';
        }
    }
    {
        std::ofstream out(dir_ / "events.dat", std::ios::trunc);
        if (!out)
            return NodeError::StorageFailure;
        for (const auto& e : events_)
            out << e << '\n';
    }
    {
        std::ofstream out(dir_ / "core-promotion.dat", std::ios::trunc);
        if (!out)
            return NodeError::StorageFailure;
        out << static_cast<int>(core_promotion_.state) << '|'
            << Esc(core_promotion_.source_location) << '|'
            << Esc(core_promotion_.target_node) << '|'
            << Esc(core_promotion_.continuity_identity) << '|'
            << (core_promotion_.identity_continuity ? 1 : 0) << '|'
            << (core_promotion_.governance_continuity ? 1 : 0) << '\n';
    }
    return NodeError::Ok;
}

Result<NodeId> NodeRegistry::RegisterLocal(const std::string& name)
{
    std::lock_guard lock(mutex_);
    Result<NodeId> r;
    if (!open_ || name.empty())
    {
        r.error = NodeError::InvalidArgument;
        return r;
    }
    for (const auto& existing : nodes_)
    {
        if (existing.name == name)
        {
            r.error = NodeError::AlreadyExists;
            return r;
        }
    }
    auto id = NewId();
    if (!id.Ok())
    {
        r.error = id.error;
        return r;
    }
    NodeRecord n;
    n.id = id.value;
    n.name = name;
    n.kind = NodeKind::LocalHost;
    // Registration is metadata, not a runtime health probe.
    n.health = NodeHealth::Unknown;
    n.last_heartbeat_unix = 0;
    n.endpoint = "local";
    nodes_.push_back(n);
    events_.push_back(std::to_string(Now()) + " register_local " + name);
    if (Save() != NodeError::Ok)
    {
        nodes_.pop_back();
        r.error = NodeError::StorageFailure;
        return r;
    }
    r.value = n.id;
    return r;
}

Result<std::size_t> NodeRegistry::EnsureSixteenLocalNodes()
{
    const auto& workspace_slugs = KnownWorkspaceBlueprints();
    if (workspace_slugs.size() != 16)
        return {NodeError::InvalidArgument, 0};

    std::size_t ensured = 0;
    for (const auto& slug : workspace_slugs)
    {
        const std::string name = "local-" + slug;
        auto existing = FindByName(name);
        NodeId id{};
        if (existing.Ok())
        {
            if ((existing.value.kind != NodeKind::LocalHost &&
                 existing.value.kind != NodeKind::WorkspaceBound) ||
                existing.value.endpoint != "local")
                return {NodeError::InvalidArgument, ensured};
            id = existing.value.id;
        }
        else
        {
            if (existing.error != NodeError::NotFound)
                return {existing.error, ensured};
            auto registered = RegisterLocal(name);
            if (!registered.Ok())
                return {registered.error, ensured};
            id = registered.value;
        }

        const LocalNodeContract contract = DefaultWorkspaceNodeContract(slug);
        auto record = Get(id);
        if (!record.Ok())
            return {record.error, ensured};

        const auto& current = record.value.contract;
        const bool configured_contract =
            current.workspace_slug == slug &&
            IsValidLocalNodeContract(current);
        if (!configured_contract)
        {
            auto set_contract = SetLocalNodeContract(id, contract);
            if (!set_contract.Ok())
                return {set_contract.error, ensured};
        }

        if (record.value.workspace_name != slug ||
            record.value.kind != NodeKind::WorkspaceBound)
        {
            const auto active_nodes = ListByWorkspace(slug);
            if (!active_nodes.Ok())
                return {active_nodes.error, ensured};
            if (!active_nodes.value.empty())
            {
                for (const auto& active : active_nodes.value)
                {
                    if (active.contract.workspace_slug != slug ||
                        !IsValidLocalNodeContract(active.contract) ||
                        active.contract.authority ||
                        !active.contract.network_none)
                        return {NodeError::InvalidArgument, ensured};
                }
                ++ensured;
                continue;
            }
            auto bind = BindWorkspace(id, slug);
            if (!bind.Ok())
                return {bind.error, ensured};
            const auto reset_health = Heartbeat(id, NodeHealth::Unknown);
            if (!reset_health.Ok())
                return {reset_health.error, ensured};
        }
        else if (record.value.kind == NodeKind::WorkspaceBound &&
                 record.value.endpoint == "local")
        {
            const auto reset_health = Heartbeat(id, NodeHealth::Unknown);
            if (!reset_health.Ok())
                return {reset_health.error, ensured};
        }
        ++ensured;
    }

    return {NodeError::Ok, ensured};
}

Result<NodeId> NodeRegistry::RegisterPeer(const std::string& name, const std::string& endpoint)
{
    std::lock_guard lock(mutex_);
    Result<NodeId> r;
    if (!open_ || name.empty() || endpoint.empty())
    {
        r.error = NodeError::InvalidArgument;
        return r;
    }
    for (const auto& existing : nodes_)
    {
        if (existing.name == name)
        {
            r.error = NodeError::AlreadyExists;
            return r;
        }
    }
    auto id = NewId();
    if (!id.Ok())
    {
        r.error = id.error;
        return r;
    }
    NodeRecord n;
    n.id = id.value;
    n.name = name;
    n.kind = NodeKind::Peer;
    n.health = NodeHealth::Unknown;
    n.last_heartbeat_unix = 0;
    n.endpoint = endpoint;
    nodes_.push_back(n);
    events_.push_back(std::to_string(Now()) + " register_peer " + name);
    if (Save() != NodeError::Ok)
    {
        nodes_.pop_back();
        r.error = NodeError::StorageFailure;
        return r;
    }
    r.value = n.id;
    return r;
}

Result<NodeRecord> NodeRegistry::Get(const NodeId& id) const
{
    std::lock_guard lock(mutex_);
    Result<NodeRecord> r;
    for (const auto& n : nodes_)
    {
        if (n.id == id)
        {
            r.value = n;
            return r;
        }
    }
    r.error = NodeError::NotFound;
    return r;
}

Result<NodeRecord> NodeRegistry::FindByName(const std::string& name) const
{
    std::lock_guard lock(mutex_);
    Result<NodeRecord> r;
    for (const auto& n : nodes_)
    {
        if (n.name == name)
        {
            r.value = n;
            return r;
        }
    }
    r.error = NodeError::NotFound;
    return r;
}

Result<std::vector<NodeRecord>> NodeRegistry::List() const
{
    std::lock_guard lock(mutex_);
    Result<std::vector<NodeRecord>> r;
    if (!open_)
    {
        r.error = NodeError::NotOpen;
        return r;
    }
    r.value = nodes_;
    return r;
}

Result<void> NodeRegistry::Heartbeat(const NodeId& id, NodeHealth health)
{
    std::lock_guard lock(mutex_);
    if (!open_)
        return Result<void>::Err(NodeError::NotOpen);
    if (health != NodeHealth::Unknown)
        return Result<void>::Err(NodeError::RuntimeUnavailable);
    for (auto& n : nodes_)
    {
        if (n.id == id)
        {
            n.health = health;
            n.last_heartbeat_unix = health == NodeHealth::Unknown ? 0 : Now();
            events_.push_back(
                std::to_string(Now()) +
                (health == NodeHealth::Unknown ? " health_reset_unknown " : " heartbeat ") +
                n.name + " " + HealthName(health));
            if (Save() != NodeError::Ok)
                return Result<void>::Err(NodeError::StorageFailure);
            return Result<void>::OkRes();
        }
    }
    return Result<void>::Err(NodeError::NotFound);
}

Result<void> NodeRegistry::MarkStale(std::uint64_t max_age_seconds)
{
    std::lock_guard lock(mutex_);
    const auto now = Now();
    for (auto& n : nodes_)
    {
        if (n.last_heartbeat_unix == 0)
            continue;
        if (now > n.last_heartbeat_unix && (now - n.last_heartbeat_unix) > max_age_seconds)
        {
            if (n.health != NodeHealth::Offline)
            {
                n.health = NodeHealth::Offline;
                events_.push_back(std::to_string(now) + " stale " + n.name);
            }
        }
    }
    if (Save() != NodeError::Ok)
        return Result<void>::Err(NodeError::StorageFailure);
    return Result<void>::OkRes();
}

Result<void> NodeRegistry::BindWorkspace(const NodeId& id, const std::string& workspace_name)
{
    if (!IsKnownWorkspaceBlueprint(workspace_name))
        return Result<void>::Err(NodeError::InvalidArgument);
    std::lock_guard lock(mutex_);
    if (!open_)
        return Result<void>::Err(NodeError::NotOpen);
    const auto node = std::find_if(
        nodes_.begin(), nodes_.end(),
        [&id](const NodeRecord& candidate) { return candidate.id == id; });
    if (node == nodes_.end())
        return Result<void>::Err(NodeError::NotFound);

    LocalNodeContract contract = node->contract;
    if (IsContractAbsent(contract))
        contract = DefaultWorkspaceNodeContract(workspace_name);
    else if (!IsValidLocalNodeContract(contract) ||
             contract.workspace_slug != workspace_name)
        return Result<void>::Err(NodeError::InvalidArgument);
    if (std::any_of(nodes_.begin(), nodes_.end(),
                    [&id, &contract](const NodeRecord& other) {
                        return other.id != id &&
                               other.contract.workspace_slug !=
                                   contract.workspace_slug &&
                               other.contract.storage_identity ==
                                   contract.storage_identity;
                    }))
        return Result<void>::Err(NodeError::InvalidArgument);

    const auto previous = *node;
    const auto previous_events_size = events_.size();
    node->workspace_name = workspace_name;
    node->contract = std::move(contract);
    if (node->kind == NodeKind::LocalHost || node->kind == NodeKind::Peer)
        node->kind = NodeKind::WorkspaceBound;
    events_.push_back(
        std::to_string(Now()) + " node.workspace.bind workspace=" +
        workspace_name + " node=" + node->name + " authority=false");
    if (Save() != NodeError::Ok)
    {
        *node = previous;
        events_.resize(previous_events_size);
        return Result<void>::Err(NodeError::StorageFailure);
    }
    return Result<void>::OkRes();
}

Result<void> NodeRegistry::UnbindWorkspace(const NodeId& id)
{
    std::lock_guard lock(mutex_);
    for (auto& n : nodes_)
    {
        if (n.id == id)
        {
            n.workspace_name.clear();
            events_.push_back(std::to_string(Now()) + " unbind " + n.name);
            if (Save() != NodeError::Ok)
                return Result<void>::Err(NodeError::StorageFailure);
            return Result<void>::OkRes();
        }
    }
    return Result<void>::Err(NodeError::NotFound);
}

Result<std::vector<NodeRecord>> NodeRegistry::ListByWorkspace(const std::string& workspace_name) const
{
    std::lock_guard lock(mutex_);
    Result<std::vector<NodeRecord>> r;
    for (const auto& n : nodes_)
    {
        if (n.workspace_name == workspace_name)
            r.value.push_back(n);
    }
    return r;
}

Result<void> NodeRegistry::SetCapabilities(const NodeId& id, const std::vector<std::string>& caps)
{
    std::lock_guard lock(mutex_);
    for (auto& n : nodes_)
    {
        if (n.id == id)
        {
            n.capabilities = caps;
            events_.push_back(std::to_string(Now()) + " caps " + n.name + " n=" + std::to_string(caps.size()));
            if (Save() != NodeError::Ok)
                return Result<void>::Err(NodeError::StorageFailure);
            return Result<void>::OkRes();
        }
    }
    return Result<void>::Err(NodeError::NotFound);
}

Result<void> NodeRegistry::SetLocalNodeContract(const NodeId& id, const LocalNodeContract& contract)
{
    if (!IsKnownWorkspaceBlueprint(contract.workspace_slug) ||
        !IsValidLocalNodeContract(contract) ||
        contract.authority || !contract.network_none)
        return Result<void>::Err(NodeError::InvalidArgument);
    std::lock_guard lock(mutex_);
    if (!open_)
        return Result<void>::Err(NodeError::NotOpen);
    const auto node = std::find_if(
        nodes_.begin(), nodes_.end(),
        [&id](const NodeRecord& candidate) { return candidate.id == id; });
    if (node == nodes_.end())
        return Result<void>::Err(NodeError::NotFound);
    if (!node->workspace_name.empty() &&
        node->workspace_name != contract.workspace_slug)
        return Result<void>::Err(NodeError::InvalidArgument);
    if (std::any_of(nodes_.begin(), nodes_.end(),
                    [&id, &contract](const NodeRecord& other) {
                        return other.id != id &&
                               other.contract.workspace_slug !=
                                   contract.workspace_slug &&
                               other.contract.storage_identity ==
                                   contract.storage_identity;
                    }))
        return Result<void>::Err(NodeError::InvalidArgument);

    const auto previous = node->contract;
    const auto previous_events_size = events_.size();
    node->contract = contract;
    events_.push_back(
        std::to_string(Now()) + " node.contract.set " +
        LocalNodeContractEventDetail(contract.workspace_slug, contract));
    if (Save() != NodeError::Ok)
    {
        node->contract = previous;
        events_.resize(previous_events_size);
        return Result<void>::Err(NodeError::StorageFailure);
    }
    return Result<void>::OkRes();
}

Result<LocalNodeContract> NodeRegistry::GetLocalNodeContract(const NodeId& id) const
{
    std::lock_guard lock(mutex_);
    for (const auto& n : nodes_)
    {
        if (n.id == id)
            return Result<LocalNodeContract>{NodeError::Ok, n.contract};
    }
    return Result<LocalNodeContract>{NodeError::NotFound, {}};
}

Result<void> NodeRegistry::PrepareWorkspaceMigration(
    const std::string& workspace,
    const std::string& target_node)
{
    if (workspace.empty() || target_node.empty() ||
        target_node == "single-machine")
        return Result<void>::Err(NodeError::InvalidArgument);

    std::lock_guard lock(mutex_);
    if (!open_)
        return Result<void>::Err(NodeError::NotOpen);
    auto node = std::find_if(
        nodes_.begin(), nodes_.end(),
        [&workspace](const NodeRecord& candidate) {
            return candidate.workspace_name == workspace;
        });
    if (node == nodes_.end())
        return Result<void>::Err(NodeError::NotFound);
    if (!IsValidLocalNodeContract(node->contract) ||
        node->name == target_node)
        return Result<void>::Err(NodeError::InvalidArgument);
    if (node->contract.migration_state == WorkspaceMigrationState::Prepared)
        return node->contract.migration_target == target_node
            ? Result<void>::OkRes()
            : Result<void>::Err(NodeError::InvalidArgument);

    const auto previous_contract = node->contract;
    const auto previous_events_size = events_.size();
    const std::string source =
        (node->contract.migration_state == WorkspaceMigrationState::Migrated ||
         node->contract.migration_state == WorkspaceMigrationState::MetadataOnly)
            ? node->contract.migration_target
            : node->contract.migration_source;
    node->contract.migration_source = source;
    node->contract.migration_state = WorkspaceMigrationState::Prepared;
    node->contract.migration_target = target_node;
    events_.push_back(
        std::to_string(Now()) +         " workspace.migration.prepared " +
        workspace + " target=" + target_node +
        " source=" + source + " storage=" + node->contract.storage_identity);
    if (Save() != NodeError::Ok)
    {
        node->contract = previous_contract;
        events_.resize(previous_events_size);
        return Result<void>::Err(NodeError::StorageFailure);
    }
    return Result<void>::OkRes();
}

Result<void> NodeRegistry::CompleteWorkspaceMigration(
    const std::string& workspace,
    const std::string& target_node)
{
    if (workspace.empty() || target_node.empty())
        return Result<void>::Err(NodeError::InvalidArgument);

    std::lock_guard lock(mutex_);
    if (!open_)
        return Result<void>::Err(NodeError::NotOpen);
    const auto node = std::find_if(
        nodes_.begin(), nodes_.end(),
        [&workspace](const NodeRecord& candidate) {
            return candidate.workspace_name == workspace;
        });
    if (node == nodes_.end())
        return Result<void>::Err(NodeError::NotFound);
    if (!IsValidLocalNodeContract(node->contract))
        return Result<void>::Err(NodeError::InvalidArgument);
    if (node->contract.migration_state == WorkspaceMigrationState::Migrated)
        return node->name == target_node &&
                       node->contract.migration_target == target_node
            ? Result<void>::OkRes()
            : Result<void>::Err(NodeError::InvalidArgument);
    if ((node->contract.migration_state == WorkspaceMigrationState::Prepared ||
         node->contract.migration_state == WorkspaceMigrationState::MetadataOnly) &&
        node->contract.migration_target == target_node)
        return Result<void>::Err(NodeError::RuntimeUnavailable);
    return Result<void>::Err(NodeError::InvalidArgument);
}

Result<CorePromotionMetadata> NodeRegistry::GetCorePromotionMetadata() const
{
    std::lock_guard lock(mutex_);
    if (!open_)
        return {NodeError::NotOpen, {}};
    return {NodeError::Ok, core_promotion_};
}

Result<void> NodeRegistry::PlanCorePromotion(const std::string& target_node)
{
    if (target_node.empty())
        return Result<void>::Err(NodeError::InvalidArgument);
    std::lock_guard lock(mutex_);
    if (!open_)
        return Result<void>::Err(NodeError::NotOpen);
    auto target = std::find_if(
        nodes_.begin(), nodes_.end(),
        [&target_node](const NodeRecord& candidate) {
            return candidate.name == target_node;
        });
    if (target == nodes_.end())
        return Result<void>::Err(NodeError::NotFound);
    if (target->kind != NodeKind::Peer || target->endpoint.empty() ||
        target->endpoint == "local" ||
        !target->workspace_name.empty() || target->hosts_federation_core)
        return Result<void>::Err(NodeError::InvalidArgument);
    if (core_promotion_.state == CorePromotionState::DedicatedFederationNode)
        return Result<void>::Err(NodeError::InvalidArgument);
    if (core_promotion_.state == CorePromotionState::PromotionPlanned)
    {
        return core_promotion_.target_node == target_node
            ? Result<void>::OkRes()
            : Result<void>::Err(NodeError::InvalidArgument);
    }

    const auto previous = core_promotion_;
    const auto previous_events_size = events_.size();
    core_promotion_.state = CorePromotionState::PromotionPlanned;
    core_promotion_.target_node = target_node;
    core_promotion_.source_location = "single-machine";
    events_.push_back(
        std::to_string(Now()) + " core.promotion.planned target=" + target_node +
        " continuity=" + core_promotion_.continuity_identity);
    if (Save() != NodeError::Ok)
    {
        core_promotion_ = previous;
        events_.resize(previous_events_size);
        return Result<void>::Err(NodeError::StorageFailure);
    }
    return Result<void>::OkRes();
}

Result<void> NodeRegistry::CompleteCorePromotion(const std::string& target_node)
{
    if (target_node.empty())
        return Result<void>::Err(NodeError::InvalidArgument);
    std::lock_guard lock(mutex_);
    if (!open_)
        return Result<void>::Err(NodeError::NotOpen);
    if (core_promotion_.state ==
        CorePromotionState::DedicatedFederationNode)
        return Result<void>::Err(NodeError::RuntimeUnavailable);
    if (core_promotion_.state != CorePromotionState::PromotionPlanned ||
        core_promotion_.target_node != target_node)
        return Result<void>::Err(NodeError::InvalidArgument);
    auto target = std::find_if(
        nodes_.begin(), nodes_.end(),
        [&target_node](const NodeRecord& candidate) {
            return candidate.name == target_node;
        });
    if (target == nodes_.end())
        return Result<void>::Err(NodeError::NotFound);
    if (target->kind != NodeKind::Peer || target->endpoint.empty() ||
        target->endpoint == "local" ||
        !target->workspace_name.empty() || target->hosts_federation_core)
        return Result<void>::Err(NodeError::InvalidArgument);
    if (std::any_of(nodes_.begin(), nodes_.end(),
                    [](const NodeRecord& candidate) {
                        return candidate.hosts_federation_core;
                    }))
        return Result<void>::Err(NodeError::InvalidArgument);

    // A plan is metadata. Promotion cannot be marked complete until a real
    // runtime provider transfers and verifies the core on the target.
    return Result<void>::Err(NodeError::RuntimeUnavailable);
}

Result<bool> NodeRegistry::NodeHasCapability(const NodeId& id, const std::string& cap_id) const
{
    std::lock_guard lock(mutex_);
    Result<bool> r;
    for (const auto& n : nodes_)
    {
        if (n.id == id)
        {
            for (const auto& c : n.capabilities)
            {
                if (c == cap_id)
                {
                    r.value = true;
                    return r;
                }
            }
            r.value = false;
            return r;
        }
    }
    r.error = NodeError::NotFound;
    return r;
}

Result<void> NodeRegistry::AppendEvent(const std::string& kind, const std::string& detail)
{
    std::lock_guard lock(mutex_);
    if (!open_)
        return Result<void>::Err(NodeError::NotOpen);
    events_.push_back(std::to_string(Now()) + " " + kind + " " + detail);
    if (Save() != NodeError::Ok)
        return Result<void>::Err(NodeError::StorageFailure);
    return Result<void>::OkRes();
}

Result<std::vector<std::string>> NodeRegistry::RecentEvents(std::size_t limit) const
{
    std::lock_guard lock(mutex_);
    Result<std::vector<std::string>> r;
    if (events_.size() <= limit)
        r.value = events_;
    else
        r.value.assign(events_.end() - static_cast<std::ptrdiff_t>(limit), events_.end());
    return r;
}

Result<PlanRouteDecision> NodeRegistry::RouteWorkspaceAction(
    const std::string& workspace_name,
    const std::string& action,
    const std::string& required_cap_id) const
{
    PlanRouteDecision out;
    out.workspace = workspace_name;
    out.action = action;
    out.capability_id = required_cap_id;
    const auto bound = ListByWorkspace(workspace_name);
    if (!bound.Ok()) return Result<PlanRouteDecision>{bound.error, out};
    if (bound.value.empty())
    {
        out.reason = "no_node_bound_to_workspace";
        return Result<PlanRouteDecision>{NodeError::Ok, out};
    }
    const NodeRecord* chosen = nullptr;
    for (const auto& n : bound.value)
    {
        if (n.health == NodeHealth::Healthy) { chosen = &n; break; }
    }
    if (chosen == nullptr) chosen = &bound.value.front();
    out.node_id_hex = IdHex(chosen->id);
    out.node_name = chosen->name;
    out.endpoint = chosen->endpoint.empty() ? "local" : chosen->endpoint;
    out.health = chosen->health;
    if (chosen->contract.workspace_slug != workspace_name ||
        !IsValidLocalNodeContract(chosen->contract) ||
        chosen->contract.authority || !chosen->contract.network_none)
    {
        out.reason = "workspace_contract_invalid_or_cross_bound";
        return Result<PlanRouteDecision>{NodeError::Ok, out};
    }
    out.workspace_context_identity = chosen->contract.storage_identity;
    if (chosen->health != NodeHealth::Healthy)
    {
        out.reason = std::string("node_unhealthy:") + HealthName(chosen->health);
        return Result<PlanRouteDecision>{NodeError::Ok, out};
    }
    if (!required_cap_id.empty())
    {
        bool has_cap = false;
        for (const auto& c : chosen->capabilities)
            if (c == required_cap_id) { has_cap = true; break; }
        if (!has_cap)
        {
            out.reason = "node_missing_capability:" + required_cap_id;
            return Result<PlanRouteDecision>{NodeError::Ok, out};
        }
    }
    out.allowed = true;
    out.reason = "routed";
    return Result<PlanRouteDecision>{NodeError::Ok, out};
}

Result<NodeExecutionReport> NodeRegistry::ExecuteOnBoundNode(
    const std::string& workspace_name,
    const std::string& action,
    const std::string& required_cap_id,
    const std::string& payload)
{
    // Payload is deliberately not passed to a process until a runtime adapter
    // has been registered and can return an execution receipt.
    static_cast<void>(payload);
    NodeExecutionReport rep;
    rep.workspace = workspace_name;
    rep.action = action;
    rep.capability_id = required_cap_id;
    const auto route = RouteWorkspaceAction(workspace_name, action, required_cap_id);
    if (!route.Ok()) return Result<NodeExecutionReport>{route.error, rep};
    rep.node_id_hex = route.value.node_id_hex;
    rep.node_name = route.value.node_name;
    rep.endpoint = route.value.endpoint;
    rep.workspace_context_identity = route.value.workspace_context_identity;
    if (!route.value.allowed)
    {
        rep.reason = route.value.reason;
        (void)AppendEvent("node_exec_denied", workspace_name + ":" + action + " reason=" + rep.reason);
        return Result<NodeExecutionReport>{NodeError::Ok, rep};
    }
    rep.executed = false;
    rep.reason = "runtime_adapter_unavailable";
    rep.output.clear();
    (void)AppendEvent(
        "node_exec_unavailable",
        "workspace=" + workspace_name + " action=" + action +
            " node=" + rep.node_name + " reason=" + rep.reason);
    return Result<NodeExecutionReport>{NodeError::Ok, rep};
}

FleetSummary NodeRegistry::GetFleetSummary() const
{
    FleetSummary fs;
    const auto all = List();
    if (!all.Ok()) return fs;
    fs.total_nodes = all.value.size();
    for (const auto& n : all.value)
    {
        if (n.health == NodeHealth::Healthy) ++fs.healthy_nodes;
        if (!n.workspace_name.empty()) ++fs.bound_workspaces;
    }
    return fs;
}

Result<NodeId> NodeRegistry::ReplaceWorkspaceNode(
    const std::string& workspace_name,
    const std::string& new_node_name,
    const std::string& endpoint)
{
    if (!IsKnownWorkspaceBlueprint(workspace_name) || new_node_name.empty())
        return Result<NodeId>{NodeError::InvalidArgument, {}};

    std::lock_guard lock(mutex_);
    if (!open_)
        return {NodeError::NotOpen, {}};
    const auto source = std::find_if(
        nodes_.begin(), nodes_.end(),
        [&workspace_name](const NodeRecord& node) {
            return node.workspace_name == workspace_name;
        });
    if (source == nodes_.end())
        return {NodeError::NotFound, {}};
    if (source->contract.migration_state != WorkspaceMigrationState::Prepared ||
        source->contract.migration_target != new_node_name)
        return {NodeError::InvalidArgument, {}};

    // A registry-only rebind is not a migration. Refuse until an adapter has
    // provisioned the target and verified archive-backed data continuity.
    (void)endpoint;
    return {NodeError::RuntimeUnavailable, {}};
}

Result<NodeId> NodeRegistry::RegisterCandidate(
    const std::string& name,
    const std::string& endpoint)
{
    Result<NodeId> result;
    if (name.empty())
    {
        result.error = NodeError::InvalidArgument;
        return result;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (!open_)
    {
        result.error = NodeError::NotOpen;
        return result;
    }
    for (const auto& node : nodes_)
    {
        if (node.name == name)
        {
            result.error = NodeError::AlreadyExists;
            result.value = node.id;
            return result;
        }
    }

    auto id = NewId();
    if (!id.Ok())
    {
        result.error = id.error;
        return result;
    }

    NodeRecord record;
    record.id = id.value;
    record.name = name;
    record.kind = NodeKind::Candidate;
    record.health = NodeHealth::Unknown;
    record.last_heartbeat_unix = 0;
    record.endpoint = endpoint;
    nodes_.push_back(record);
    if (Save() != NodeError::Ok)
    {
        nodes_.pop_back();
        result.error = NodeError::StorageFailure;
        return result;
    }
    result.value = record.id;
    return result;
}

std::vector<DiscoveredCandidate> NodeRegistry::DiscoverCandidates(const std::vector<std::string>& targets) {
    std::vector<DiscoveredCandidate> out;
    std::uint64_t ram_mb = 0;
    std::uint32_t logical_cpu_count = 0;
    if (host_resource_provider_)
    {
        const auto resources = host_resource_provider_->Snapshot();
        if (resources)
        {
            ram_mb = resources->total_memory_bytes / (1024ULL * 1024ULL);
            logical_cpu_count = resources->logical_cpu_count;
        }
    }
    std::string local_substrate = "unknown";
    if (host_identity_provider_)
    {
        const auto identity = host_identity_provider_->Snapshot();
        if (identity)
        {
            if (identity->sovereign_release_marker_present &&
                identity->distribution_id == "nixos")
            {
                local_substrate = "nixos-sovereign";
            }
            else if (!identity->distribution_id.empty())
            {
                local_substrate = identity->distribution_id;
            }
            else if (!identity->platform_family.empty())
            {
                local_substrate = identity->platform_family;
            }
        }
    }

    DiscoveredCandidate s{"candidate-local-host", "127.0.0.1:8765",
        local_substrate,
        "", logical_cpu_count, ram_mb,
        TcpProbe("127.0.0.1", 11434), TcpProbe("127.0.0.1", 22), TcpProbe("127.0.0.1", 8765), false};
    s.role_hint = (s.ram_mb >= 32768 || s.has_ollama) ? "compute_and_intelligence" : "general_worker";
    s.staged = RegisterCandidate(s.name, s.endpoint).Ok();
    out.push_back(s);
    for (std::size_t i = 0; i < targets.size(); ++i) {
        if (targets[i].empty()) continue;
        auto col = targets[i].find(':');
        std::string host = col == std::string::npos ? targets[i] : targets[i].substr(0, col);
        std::uint16_t port = col == std::string::npos ? 0 : static_cast<std::uint16_t>(std::stoi(targets[i].substr(col + 1)));
        bool pd = TcpProbe(host, 8765), po = TcpProbe(host, 11434), ps = TcpProbe(host, 22);
        bool pc = (port && port != 8765 && port != 11434 && port != 22) ? TcpProbe(host, port) : false;
        DiscoveredCandidate c{"candidate-" + host + "-" + std::to_string(i + 1), port ? targets[i] : host + ":22",
            pd ? "sovereign-node" : (ps ? "ssh-provisionable" : "remote-endpoint"),
            po ? "ai_inference_node" : (pd ? "federated_worker" : (ps ? "install_target" : "unreachable")),
            1, 0, po, ps, pd, false};
        if (pd || po || ps || pc) c.staged = RegisterCandidate(c.name, c.endpoint).Ok();
        out.push_back(c);
    }
    return out;
}
} // namespace sovereign::node
