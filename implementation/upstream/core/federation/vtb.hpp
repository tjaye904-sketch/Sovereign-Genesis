#pragma once

#include "peer_auth.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace sovereign::audit
{
class AuditLog;
}

namespace sovereign::federation
{

enum class VtbState : std::uint8_t
{
    PendingOwner = 0,
    Quarantined,
    Shadow,
    Enrolled,
    Revoked
};

enum class VtbTier : std::uint8_t
{
    OwnerGate = 0
};

enum class VtbError : std::uint8_t
{
    Ok = 0,
    InvalidArgument,
    AlreadyExists,
    NotFound,
    InvalidState,
    NetworkEgressNotAllowed,
    StorageFailure,
    NotOpen
};

template <typename T>
struct VtbResult
{
    VtbError error{VtbError::Ok};
    T value{};
    [[nodiscard]] bool Ok() const noexcept { return error == VtbError::Ok; }
};

template <>
struct VtbResult<void>
{
    VtbError error{VtbError::Ok};
    [[nodiscard]] bool Ok() const noexcept { return error == VtbError::Ok; }
};

struct VtbEnrollment
{
    std::string node_id;
    VtbState state{VtbState::PendingOwner};
    bool owner_approved{false};
    std::vector<std::string> tools;
    std::vector<std::string> egress;
    std::uint64_t created_at{0};
    VtbTier tier{VtbTier::OwnerGate};
    bool network_authority{false};
    bool node_compute{true};
};

const char* VtbStateName(VtbState state) noexcept;
const char* VtbErrorToString(VtbError error) noexcept;

class OwnerGate
{
public:
    // Egress is rejected: OwnerGate grants node compute only, never network authority.
    VtbResult<VtbEnrollment> Enroll(const std::string& node_id,
                                    const std::vector<std::string>& tools = {},
                                    const std::vector<std::string>& egress = {},
                                    std::uint64_t created_at = 0);
    VtbResult<VtbEnrollment> Approve(const std::string& node_id);
    VtbResult<VtbEnrollment> Quarantine(const std::string& node_id);
    VtbResult<VtbEnrollment> SetShadow(const std::string& node_id);
    VtbResult<VtbEnrollment> Revoke(const std::string& node_id);

    [[nodiscard]] VtbResult<VtbEnrollment> Get(const std::string& node_id) const;
    [[nodiscard]] std::vector<VtbEnrollment> List() const;

private:
    mutable std::mutex mutex_;
    std::map<std::string, VtbEnrollment> enrollments_;
};

using VtbOwnerGate = OwnerGate;

class VtbEngine
{
public:
    VtbEngine();
    ~VtbEngine();

    VtbEngine(const VtbEngine&) = delete;
    VtbEngine& operator=(const VtbEngine&) = delete;

    [[nodiscard]] bool Open(const std::filesystem::path& data_root);
    void Close() noexcept;

    [[nodiscard]] VtbResult<VtbEnrollment> RequestEnrollment(
        const std::string& node_id,
        const std::vector<std::string>& tools = {},
        const std::vector<std::string>& egress = {});
    [[nodiscard]] VtbResult<VtbEnrollment> ApproveOwner(const std::string& node_id);
    [[nodiscard]] VtbResult<VtbEnrollment> Revoke(const std::string& node_id);
    [[nodiscard]] VtbResult<VtbEnrollment> SetShadow(const std::string& node_id);
    [[nodiscard]] VtbResult<VtbEnrollment> Quarantine(const std::string& node_id);
    [[nodiscard]] std::vector<VtbEnrollment> List() const;

    // Peer authentication proves identity only; it never changes VTB policy.
    [[nodiscard]] PeerAuth* PeerAuthentication() noexcept;

private:
    [[nodiscard]] bool LoadLocked();
    [[nodiscard]] bool SaveLocked() const;
    [[nodiscard]] bool AuditLocked(const char* action, const VtbEnrollment& enrollment);

    mutable std::mutex mutex_;
    bool open_{false};
    std::filesystem::path file_;
    std::map<std::string, VtbEnrollment> enrollments_;
    std::unique_ptr<PeerAuth> peer_auth_;
    std::unique_ptr<sovereign::audit::AuditLog> audit_;
};

} // namespace sovereign::federation
