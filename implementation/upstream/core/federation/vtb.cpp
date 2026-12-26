#include "vtb.hpp"

#include "audit_log.hpp"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <fstream>
#include <iomanip>
#include <memory>
#include <sstream>
#include <system_error>
#include <utility>

namespace sovereign::federation
{

namespace
{

constexpr char kVtbFileHeader[] = "SOVEREIGN_VTB_V1";

std::uint64_t NowSeconds()
{
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(
                                          std::chrono::system_clock::now().time_since_epoch())
                                          .count());
}

bool IsToken(const std::string& value)
{
    return !value.empty() && std::all_of(value.begin(), value.end(), [](unsigned char ch) {
        return !std::isspace(ch);
    });
}

bool HasUniqueTokens(const std::vector<std::string>& values)
{
    for (std::size_t i = 0; i < values.size(); ++i)
    {
        if (!IsToken(values[i]) ||
            std::find(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(i), values[i]) !=
                values.begin() + static_cast<std::ptrdiff_t>(i))
            return false;
    }
    return true;
}

} // namespace

const char* VtbStateName(VtbState state) noexcept
{
    switch (state)
    {
        case VtbState::PendingOwner: return "pending_owner";
        case VtbState::Quarantined: return "quarantined";
        case VtbState::Shadow: return "shadow";
        case VtbState::Enrolled: return "enrolled";
        case VtbState::Revoked: return "revoked";
    }
    return "unknown";
}

const char* VtbErrorToString(VtbError error) noexcept
{
    switch (error)
    {
        case VtbError::Ok: return "ok";
        case VtbError::InvalidArgument: return "invalid_argument";
        case VtbError::AlreadyExists: return "already_exists";
        case VtbError::NotFound: return "not_found";
        case VtbError::InvalidState: return "invalid_state";
        case VtbError::NetworkEgressNotAllowed: return "network_egress_not_allowed";
        case VtbError::StorageFailure: return "storage_failure";
        case VtbError::NotOpen: return "not_open";
    }
    return "unknown_error";
}

VtbResult<VtbEnrollment> OwnerGate::Enroll(const std::string& node_id,
                                           const std::vector<std::string>& tools,
                                           const std::vector<std::string>& egress,
                                           std::uint64_t created_at)
{
    VtbResult<VtbEnrollment> result;
    if (!IsToken(node_id) || !HasUniqueTokens(tools) || !HasUniqueTokens(egress))
    {
        result.error = VtbError::InvalidArgument;
        return result;
    }
    if (!egress.empty())
    {
        result.error = VtbError::NetworkEgressNotAllowed;
        return result;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (enrollments_.count(node_id) != 0)
    {
        result.error = VtbError::AlreadyExists;
        return result;
    }

    VtbEnrollment enrollment;
    enrollment.node_id = node_id;
    enrollment.tools = tools;
    enrollment.created_at = created_at == 0 ? NowSeconds() : created_at;
    enrollments_.emplace(node_id, enrollment);
    result.value = std::move(enrollment);
    return result;
}

VtbResult<VtbEnrollment> OwnerGate::Approve(const std::string& node_id)
{
    VtbResult<VtbEnrollment> result;
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = enrollments_.find(node_id);
    if (it == enrollments_.end())
    {
        result.error = VtbError::NotFound;
        return result;
    }
    if (it->second.state == VtbState::Revoked)
    {
        result.error = VtbError::InvalidState;
        return result;
    }

    it->second.owner_approved = true;
    it->second.state = VtbState::Enrolled;
    result.value = it->second;
    return result;
}

VtbResult<VtbEnrollment> OwnerGate::Quarantine(const std::string& node_id)
{
    VtbResult<VtbEnrollment> result;
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = enrollments_.find(node_id);
    if (it == enrollments_.end())
    {
        result.error = VtbError::NotFound;
        return result;
    }
    if (it->second.state == VtbState::Revoked || !it->second.owner_approved)
    {
        result.error = VtbError::InvalidState;
        return result;
    }

    it->second.state = VtbState::Quarantined;
    result.value = it->second;
    return result;
}

VtbResult<VtbEnrollment> OwnerGate::SetShadow(const std::string& node_id)
{
    VtbResult<VtbEnrollment> result;
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = enrollments_.find(node_id);
    if (it == enrollments_.end())
    {
        result.error = VtbError::NotFound;
        return result;
    }
    if (it->second.state == VtbState::Revoked || !it->second.owner_approved)
    {
        result.error = VtbError::InvalidState;
        return result;
    }

    it->second.state = VtbState::Shadow;
    result.value = it->second;
    return result;
}

VtbResult<VtbEnrollment> OwnerGate::Revoke(const std::string& node_id)
{
    VtbResult<VtbEnrollment> result;
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = enrollments_.find(node_id);
    if (it == enrollments_.end())
    {
        result.error = VtbError::NotFound;
        return result;
    }

    it->second.state = VtbState::Revoked;
    it->second.owner_approved = false;
    result.value = it->second;
    return result;
}

VtbResult<VtbEnrollment> OwnerGate::Get(const std::string& node_id) const
{
    VtbResult<VtbEnrollment> result;
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = enrollments_.find(node_id);
    if (it == enrollments_.end())
    {
        result.error = VtbError::NotFound;
        return result;
    }
    result.value = it->second;
    return result;
}

std::vector<VtbEnrollment> OwnerGate::List() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<VtbEnrollment> result;
    result.reserve(enrollments_.size());
    for (const auto& [node_id, enrollment] : enrollments_)
    {
        (void)node_id;
        result.push_back(enrollment);
    }
    return result;
}

VtbEngine::VtbEngine() = default;

VtbEngine::~VtbEngine()
{
    Close();
}

bool VtbEngine::Open(const std::filesystem::path& data_root)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (audit_)
        audit_->Close();
    open_ = false;
    enrollments_.clear();
    peer_auth_.reset();
    audit_.reset();

    std::error_code ec;
    const auto federation_dir = data_root / "federation";
    std::filesystem::create_directories(federation_dir, ec);
    if (ec)
        return false;

    file_ = federation_dir / "vtb.dat";
    enrollments_.clear();
    peer_auth_ = std::make_unique<PeerAuth>(data_root);
    audit_ = std::make_unique<sovereign::audit::AuditLog>();
    if (audit_->Open(data_root / "audit") != sovereign::audit::AuditError::Ok ||
        !LoadLocked())
    {
        audit_->Close();
        peer_auth_.reset();
        audit_.reset();
        open_ = false;
        return false;
    }

    open_ = true;
    return true;
}

void VtbEngine::Close() noexcept
{
    std::lock_guard<std::mutex> lock(mutex_);
    open_ = false;
    enrollments_.clear();
    peer_auth_.reset();
    if (audit_)
        audit_->Close();
    audit_.reset();
}

bool VtbEngine::LoadLocked()
{
    std::ifstream input(file_, std::ios::binary);
    if (!input)
        return !std::filesystem::exists(file_);

    std::string header;
    if (!std::getline(input, header) || header != kVtbFileHeader)
        return false;

    std::map<std::string, VtbEnrollment> loaded;
    std::string line;
    while (std::getline(input, line))
    {
        if (line.empty())
            continue;

        std::istringstream fields(line);
        VtbEnrollment enrollment;
        unsigned int state = 0;
        unsigned int tier = 0;
        unsigned int approved = 0;
        unsigned int network_authority = 0;
        unsigned int node_compute = 0;
        std::size_t tool_count = 0;
        std::size_t egress_count = 0;
        if (!(fields >> std::quoted(enrollment.node_id) >> state >> approved >>
              enrollment.created_at >> tier >> network_authority >> node_compute >>
              egress_count >> tool_count) ||
            state > static_cast<unsigned int>(VtbState::Revoked) ||
            tier != static_cast<unsigned int>(VtbTier::OwnerGate) || approved > 1 ||
            network_authority != 0 || node_compute != 1 || egress_count != 0 ||
            tool_count > 4096 || enrollment.node_id.empty())
            return false;

        enrollment.state = static_cast<VtbState>(state);
        enrollment.owner_approved = approved != 0;
        enrollment.tier = VtbTier::OwnerGate;
        enrollment.network_authority = false;
        enrollment.node_compute = true;
        const bool approved_state = enrollment.state == VtbState::Quarantined ||
                                    enrollment.state == VtbState::Shadow ||
                                    enrollment.state == VtbState::Enrolled;
        if (enrollment.owner_approved != approved_state)
            return false;

        for (std::size_t i = 0; i < tool_count; ++i)
        {
            std::string tool;
            if (!(fields >> std::quoted(tool)))
                return false;
            enrollment.tools.push_back(std::move(tool));
        }
        std::string extra;
        if (fields >> extra || !HasUniqueTokens(enrollment.tools) ||
            loaded.count(enrollment.node_id) != 0)
            return false;

        loaded.emplace(enrollment.node_id, std::move(enrollment));
    }
    if (input.bad())
        return false;

    enrollments_ = std::move(loaded);
    return true;
}

bool VtbEngine::SaveLocked() const
{
    std::error_code ec;
    std::filesystem::create_directories(file_.parent_path(), ec);
    if (ec)
        return false;

    const auto temporary = file_.string() + ".tmp";
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output)
            return false;
        output << kVtbFileHeader << '\n';
        for (const auto& [node_id, enrollment] : enrollments_)
        {
            output << std::quoted(node_id) << ' '
                   << static_cast<unsigned int>(enrollment.state) << ' '
                   << (enrollment.owner_approved ? 1 : 0) << ' '
                   << enrollment.created_at << ' '
                   << static_cast<unsigned int>(VtbTier::OwnerGate) << " 0 1 0 "
                   << enrollment.tools.size();
            for (const auto& tool : enrollment.tools)
                output << ' ' << std::quoted(tool);
            output << '\n';
        }
        if (!output.good())
            return false;
    }

    std::filesystem::permissions(
        temporary,
        std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
        std::filesystem::perm_options::replace,
        ec);
    if (ec)
    {
        std::filesystem::remove(temporary);
        return false;
    }
    std::filesystem::rename(temporary, file_, ec);
    if (ec)
        std::filesystem::remove(temporary);
    return !ec;
}

bool VtbEngine::AuditLocked(const char* action, const VtbEnrollment& enrollment)
{
    if (!audit_)
        return false;
    sovereign::audit::AuditEntry entry;
    entry.category = "identity";
    entry.action = action;
    entry.subject = enrollment.node_id;
    entry.detail = std::string("tier=owner_gate state=") + VtbStateName(enrollment.state);
    return audit_->Append(entry).Ok();
}

VtbResult<VtbEnrollment> VtbEngine::RequestEnrollment(
    const std::string& node_id,
    const std::vector<std::string>& tools,
    const std::vector<std::string>& egress)
{
    VtbResult<VtbEnrollment> result;
    if (!IsToken(node_id) || !HasUniqueTokens(tools) || !HasUniqueTokens(egress))
    {
        result.error = VtbError::InvalidArgument;
        return result;
    }
    if (!egress.empty())
    {
        result.error = VtbError::NetworkEgressNotAllowed;
        return result;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (!open_)
    {
        result.error = VtbError::NotOpen;
        return result;
    }
    if (enrollments_.count(node_id) != 0)
    {
        result.error = VtbError::AlreadyExists;
        return result;
    }

    VtbEnrollment enrollment;
    enrollment.node_id = node_id;
    enrollment.tools = tools;
    enrollment.created_at = NowSeconds();
    auto [it, inserted] = enrollments_.emplace(node_id, std::move(enrollment));
    (void)inserted;
    if (!SaveLocked() || !AuditLocked("vtb_enrollment_requested", it->second))
    {
        enrollments_.erase(it);
        static_cast<void>(SaveLocked());
        result.error = VtbError::StorageFailure;
        return result;
    }
    result.value = it->second;
    return result;
}

VtbResult<VtbEnrollment> VtbEngine::ApproveOwner(const std::string& node_id)
{
    VtbResult<VtbEnrollment> result;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!open_)
    {
        result.error = VtbError::NotOpen;
        return result;
    }
    auto it = enrollments_.find(node_id);
    if (it == enrollments_.end())
    {
        result.error = VtbError::NotFound;
        return result;
    }
    if ((it->second.state != VtbState::PendingOwner &&
         it->second.state != VtbState::Quarantined &&
         it->second.state != VtbState::Shadow) ||
        (it->second.state == VtbState::PendingOwner && it->second.owner_approved))
    {
        result.error = VtbError::InvalidState;
        return result;
    }

    const auto previous = it->second;
    it->second.owner_approved = true;
    it->second.state = VtbState::Enrolled;
    if (!SaveLocked() || !AuditLocked("vtb_owner_approved", it->second))
    {
        it->second = previous;
        static_cast<void>(SaveLocked());
        result.error = VtbError::StorageFailure;
        return result;
    }
    result.value = it->second;
    return result;
}

VtbResult<VtbEnrollment> VtbEngine::Revoke(const std::string& node_id)
{
    VtbResult<VtbEnrollment> result;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!open_)
    {
        result.error = VtbError::NotOpen;
        return result;
    }
    auto it = enrollments_.find(node_id);
    if (it == enrollments_.end())
    {
        result.error = VtbError::NotFound;
        return result;
    }
    if (it->second.state == VtbState::Revoked)
    {
        result.value = it->second;
        return result;
    }

    const auto previous = it->second;
    it->second.state = VtbState::Revoked;
    it->second.owner_approved = false;
    if (!SaveLocked() || !AuditLocked("vtb_revoked", it->second))
    {
        it->second = previous;
        static_cast<void>(SaveLocked());
        result.error = VtbError::StorageFailure;
        return result;
    }
    if (peer_auth_ && peer_auth_->IsEnrolled(node_id))
    {
        const auto revoked = peer_auth_->Revoke(node_id);
        if (!revoked.Ok())
        {
            result.error = VtbError::StorageFailure;
            return result;
        }
    }
    result.value = it->second;
    return result;
}

VtbResult<VtbEnrollment> VtbEngine::SetShadow(const std::string& node_id)
{
    VtbResult<VtbEnrollment> result;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!open_)
    {
        result.error = VtbError::NotOpen;
        return result;
    }
    auto it = enrollments_.find(node_id);
    if (it == enrollments_.end())
    {
        result.error = VtbError::NotFound;
        return result;
    }
    if (it->second.state == VtbState::Revoked || !it->second.owner_approved)
    {
        result.error = VtbError::InvalidState;
        return result;
    }

    const auto previous = it->second;
    it->second.state = VtbState::Shadow;
    if (!SaveLocked() || !AuditLocked("vtb_shadow_enabled", it->second))
    {
        it->second = previous;
        static_cast<void>(SaveLocked());
        result.error = VtbError::StorageFailure;
        return result;
    }
    result.value = it->second;
    return result;
}

VtbResult<VtbEnrollment> VtbEngine::Quarantine(const std::string& node_id)
{
    VtbResult<VtbEnrollment> result;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!open_)
    {
        result.error = VtbError::NotOpen;
        return result;
    }
    auto it = enrollments_.find(node_id);
    if (it == enrollments_.end())
    {
        result.error = VtbError::NotFound;
        return result;
    }
    if (it->second.state == VtbState::Revoked || !it->second.owner_approved)
    {
        result.error = VtbError::InvalidState;
        return result;
    }

    const auto previous = it->second;
    it->second.state = VtbState::Quarantined;
    if (!SaveLocked() || !AuditLocked("vtb_quarantined", it->second))
    {
        it->second = previous;
        static_cast<void>(SaveLocked());
        result.error = VtbError::StorageFailure;
        return result;
    }
    result.value = it->second;
    return result;
}

std::vector<VtbEnrollment> VtbEngine::List() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<VtbEnrollment> result;
    if (!open_)
        return result;
    result.reserve(enrollments_.size());
    for (const auto& [node_id, enrollment] : enrollments_)
    {
        (void)node_id;
        result.push_back(enrollment);
    }
    return result;
}

PeerAuth* VtbEngine::PeerAuthentication() noexcept
{
    std::lock_guard<std::mutex> lock(mutex_);
    return peer_auth_.get();
}

} // namespace sovereign::federation
