#include "capability_registry.hpp"

#include <fstream>

namespace sovereign::capability
{
namespace
{

std::string Esc(const std::string& s)
{
    std::string o;
    for (char c : s)
    {
        if (c == '|' || c == '\\' || c == '\n')
        {
            o.push_back('\\');
            o.push_back(c == '\n' ? 'n' : c);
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

} // namespace

CapabilityError CapabilityRegistry::Open(const std::filesystem::path& data_root)
{
    std::lock_guard lock(mutex_);
    std::error_code ec;
    auto dir = data_root / "capability";
    std::filesystem::create_directories(dir, ec);
    if (ec)
        return CapabilityError::StorageFailure;
    path_ = dir / "registry.dat";
    open_ = true;
    return Load();
}

void CapabilityRegistry::Close() noexcept
{
    std::lock_guard lock(mutex_);
    if (open_)
        static_cast<void>(Save());
    open_ = false;
}

CapabilityError CapabilityRegistry::Load()
{
    items_.clear();
    std::ifstream in(path_);
    if (!in)
        return CapabilityError::Ok;
    std::string line;
    while (std::getline(in, line))
    {
        if (line.empty())
            continue;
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
        if (p.size() < 4)
            continue;
        Capability c;
        c.id = p[0];
        c.description = p[1];
        c.enabled = (p[2] == "1");
        c.source = p[3];
        c.lock_state = p.size() < 5
                           ? CapabilityLockState::Unlocked
                           : (p[4] == "unlocked" ? CapabilityLockState::Unlocked
                                                 : CapabilityLockState::Locked);
        items_.push_back(std::move(c));
    }
    return CapabilityError::Ok;
}

CapabilityError CapabilityRegistry::Save() const
{
    std::ofstream out(path_, std::ios::trunc);
    if (!out)
        return CapabilityError::StorageFailure;
    for (const auto& c : items_)
    {
        out << Esc(c.id) << '|' << Esc(c.description) << '|'
            << (c.enabled ? '1' : '0') << '|' << Esc(c.source) << '|'
            << (c.lock_state == CapabilityLockState::Unlocked ? "unlocked" : "locked")
            << '\n';
    }
    return CapabilityError::Ok;
}

Result<std::size_t> CapabilityRegistry::SeedDefaults()
{
    std::lock_guard lock(mutex_);
    Result<std::size_t> r;
    if (!open_)
    {
        r.error = CapabilityError::NotOpen;
        return r;
    }
    const struct
    {
        const char* id;
        const char* desc;
        bool enabled_by_default;
        bool locked_by_default;
    } seeds[] = {
        {"host.cli", "Local sovereign-cli surface", true, false},
        {"host.daemon", "User sovereign-daemon orchestrator", true, false},
        {"host.computer_use", "Browser/desktop computer-use server", true, false},
        {"host.sys", "Host OS actuation (app open, services)", true, false},
        {"host.mission_control", "Mission Control hub UI", true, false},
        {"model.chat", "Ollama chat routing", true, false},
        {"model.embed", "Embedding model routing", true, false},
        {"cognitive.plan", "Cognitive plan / loop", true, false},
        {"cognitive.orchestrate", "Orchestration engine", true, false},
        {"governance.approve", "Governance approve/reject path", true, false},
        {"memory.facets", "Faceted memory", true, false},
        {"secrets.store", "Secret manager", true, false},
        {"workspace.controller", "Workspace activate/suspend", true, false},
        {"sync.peer", "Owner-approved workspace-scoped peer bundle export/import", false, true},
        {"voice.speak", "TTS output", true, false},
        {"voice.listen", "STT input", true, false},
        {"host.execute", "Governed execute", false, true},
        {"host.provision", "Owner-governed node/workspace provisioning", false, true},
        {"workspace.runtime.inspect", "Read-only workspace runtime/provider inspection", true, false},
        {"workspace.runtime.manage", "Owner-governed workspace runtime lifecycle and snapshot management", false, true},
        {"workspace.runtime.execute", "Owner-governed task execution inside isolated workspaces", false, true},
        {"workspace.runtime.trust", "Owner-governed provider key enrollment, rotation, and revocation", false, true},
        {"infrastructure.adapter.trust", "Owner-governed trust enrollment, replacement, suspension, reinstatement, and revocation for replaceable adapters", false, true},
        {"workspace.runtime.activate", "Owner-governed hybrid runtime provider activation and session establishment", false, true},
        {"memory.global_read", "Cross-workspace memory listing and inspection", false, true},
        {"host.purpose", "Purpose automation", true, false},
        {"host.voice", "Voice routing and speech output", true, false},
        {"host.microphone", "Microphone capture and ambient voice input", false, true},
        {"host.camera", "Camera capture and visual owner-presence sensing", false, true},
    };
    std::size_t added = 0;
    for (const auto& s : seeds)
    {
        bool found = false;
        for (auto& it : items_)
        {
            if (it.id == s.id)
            {
                found = true;
                // Upgrade legacy seed defaults to the current deny-by-default
                // policy. Explicitly owner-approved state is preserved.
                if ((it.id == "host.execute" || it.id == "host.provision") &&
                    it.source == "seed")
                {
                    it.enabled = false;
                    it.lock_state = CapabilityLockState::Locked;
                }
                break;
            }
        }
        if (!found)
        {
            Capability c;
            c.id = s.id;
            c.description = s.desc;
            c.enabled = s.enabled_by_default;
            c.source = "seed";
            c.lock_state = s.locked_by_default
                ? CapabilityLockState::Locked
                : CapabilityLockState::Unlocked;
            items_.push_back(std::move(c));
            ++added;
        }
    }
    if (Save() != CapabilityError::Ok)
    {
        r.error = CapabilityError::StorageFailure;
        return r;
    }
    r.value = added;
    return r;

}

Result<void> CapabilityRegistry::Register(const Capability& cap)
{
    std::lock_guard lock(mutex_);
    if (!open_)
        return Result<void>::Err(CapabilityError::NotOpen);
    if (cap.id.empty())
        return Result<void>::Err(CapabilityError::InvalidArgument);
    for (auto& it : items_)
    {
        if (it.id == cap.id)
        {
            if (it.lock_state == CapabilityLockState::Locked)
                return Result<void>::Err(CapabilityError::LockViolation);
            it.description = cap.description.empty() ? it.description : cap.description;
            it.enabled = cap.enabled;
            it.source = cap.source.empty() ? it.source : cap.source;
            if (Save() != CapabilityError::Ok)
                return Result<void>::Err(CapabilityError::StorageFailure);
            return Result<void>::OkRes();
        }
    }
    Capability registered = cap;
    if (registered.lock_state == CapabilityLockState::Locked)
        registered.enabled = false;
    items_.push_back(std::move(registered));
    if (Save() != CapabilityError::Ok)
        return Result<void>::Err(CapabilityError::StorageFailure);
    return Result<void>::OkRes();
}

Result<void> CapabilityRegistry::SetEnabled(const std::string& id, bool enabled)
{
    std::lock_guard lock(mutex_);
    if (!open_)
        return Result<void>::Err(CapabilityError::NotOpen);
    for (auto& it : items_)
    {
        if (it.id == id)
        {
            if (it.lock_state == CapabilityLockState::Locked && enabled)
                return Result<void>::Err(CapabilityError::LockViolation);
            it.enabled = enabled;
            if (Save() != CapabilityError::Ok)
                return Result<void>::Err(CapabilityError::StorageFailure);
            return Result<void>::OkRes();
        }
    }
    return Result<void>::Err(CapabilityError::NotFound);
}

Result<void> CapabilityRegistry::SetLockState(const std::string& id, CapabilityLockState state)
{
    std::lock_guard lock(mutex_);
    if (!open_)
        return Result<void>::Err(CapabilityError::NotOpen);
    for (auto& it : items_)
    {
        if (it.id == id)
        {
            it.lock_state = state;
            if (state == CapabilityLockState::Locked)
                it.enabled = false;
            else
                it.source = "owner-approved";
            if (Save() != CapabilityError::Ok)
                return Result<void>::Err(CapabilityError::StorageFailure);
            return Result<void>::OkRes();
        }
    }
    return Result<void>::Err(CapabilityError::NotFound);
}

Result<Capability> CapabilityRegistry::Get(const std::string& id) const
{
    std::lock_guard lock(mutex_);
    Result<Capability> r;
    if (!open_)
    {
        r.error = CapabilityError::NotOpen;
        return r;
    }
    for (const auto& it : items_)
    {
        if (it.id == id)
        {
            r.value = it;
            return r;
        }
    }
    r.error = CapabilityError::NotFound;
    return r;
}

Result<CapabilityLockState> CapabilityRegistry::GetLockState(const std::string& id) const
{
    std::lock_guard lock(mutex_);
    Result<CapabilityLockState> r;
    if (!open_)
    {
        r.error = CapabilityError::NotOpen;
        return r;
    }
    for (const auto& it : items_)
    {
        if (it.id == id)
        {
            r.value = it.lock_state;
            return r;
        }
    }
    r.error = CapabilityError::NotFound;
    return r;
}

Result<std::vector<Capability>> CapabilityRegistry::List() const
{
    std::lock_guard lock(mutex_);
    Result<std::vector<Capability>> r;
    if (!open_)
    {
        r.error = CapabilityError::NotOpen;
        return r;
    }
    r.value = items_;
    return r;
}

Result<bool> CapabilityRegistry::IsEnabled(const std::string& id) const
{
    std::lock_guard lock(mutex_);
    Result<bool> r;
    if (!open_)
    {
        r.error = CapabilityError::NotOpen;
        return r;
    }
    for (const auto& it : items_)
    {
        if (it.id == id)
        {
            r.value = it.enabled && it.lock_state == CapabilityLockState::Unlocked;
            return r;
        }
    }
    // Unknown capability → fail closed
    r.value = false;
    return r;
}

} // namespace sovereign::capability
