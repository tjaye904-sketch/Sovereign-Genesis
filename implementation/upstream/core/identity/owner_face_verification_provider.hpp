#pragma once

#include "owner_face_matcher.hpp"
#include "owner_face_template_store.hpp"
#include "owner_verification.hpp"
#include "../common/secure_random.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace sovereign::identity
{

struct OwnerFaceVerificationConfig
{
    std::uint64_t challenge_lifetime_seconds{45};
    std::uint64_t evidence_lifetime_seconds{90};
    std::size_t max_pending_challenges{16};
    double minimum_cosine_similarity{0.45};
    bool similarity_threshold_qualified{false};
    float minimum_yaw_displacement{0.12F};
    float minimum_pitch_displacement{0.06F};
    float maximum_center_yaw_displacement{0.06F};
    float maximum_center_pitch_displacement{0.04F};
};

class LocalOwnerFaceVerificationProvider final : public OwnerFaceVerificationProvider
{
public:
    using ClockProvider = std::function<std::uint64_t()>;

    LocalOwnerFaceVerificationProvider(
        OwnerFaceTemplateStore& template_store,
        OwnerFaceMatcher& matcher,
        OwnerFaceVerificationConfig config = {},
        common::SecureRandomBytesProvider random_bytes_provider = nullptr,
        ClockProvider clock_provider = {});

    [[nodiscard]] IdentityError Open();

    [[nodiscard]] OwnerVerificationMethod Method() const noexcept override;
    [[nodiscard]] Result<OwnerFaceChallenge> BeginChallenge(
        OwnerFaceChallengePurpose purpose,
        const std::string& credential_id,
        std::uint64_t now_unix_seconds) override;
    [[nodiscard]] Result<OwnerVerificationEvidence> Verify(
        const OwnerVerificationRequest& request) override;
    [[nodiscard]] bool IsCredentialActive(
        const std::string& credential_id) const override;
    [[nodiscard]] Result<void> Enroll(
        const OwnerVerificationRequest& request,
        std::uint64_t now_unix_seconds) override;
    [[nodiscard]] Result<void> RevokeCredential(
        const std::string& credential_id) override;

private:
    struct ChallengeState
    {
        OwnerFaceChallenge public_challenge;
    };

    struct ProofFrame
    {
        std::uint64_t monotonic_milliseconds{0};
        OwnerFaceFrameView frame;
    };

    [[nodiscard]] Result<ChallengeState> TakeChallenge(
        const std::string& challenge_id,
        const std::string& credential_id,
        OwnerFaceChallengePurpose purpose,
        std::uint64_t now_unix_seconds);
    [[nodiscard]] Result<std::vector<OwnerFaceObservation>> AnalyzeProof(
        std::span<const std::uint8_t> proof,
        const std::string& expected_challenge_id) const;
    [[nodiscard]] bool PassesLiveness(
        const std::vector<OwnerFaceObservation>& observations,
        const OwnerFaceChallenge& challenge) const;
    [[nodiscard]] Result<std::vector<ProofFrame>> ParseProof(
        std::span<const std::uint8_t> proof,
        const std::string& expected_challenge_id) const;
    [[nodiscard]] std::uint64_t NowUnixSeconds() const;
    [[nodiscard]] static bool ValidCredentialId(const std::string& id);

    OwnerFaceTemplateStore& template_store_;
    OwnerFaceMatcher& matcher_;
    OwnerFaceVerificationConfig config_;
    common::SecureRandomBytesProvider random_bytes_provider_{nullptr};
    ClockProvider clock_provider_;
    mutable std::mutex mutex_;
    std::unordered_map<std::string, ChallengeState> pending_challenges_;
};

} // namespace sovereign::identity
