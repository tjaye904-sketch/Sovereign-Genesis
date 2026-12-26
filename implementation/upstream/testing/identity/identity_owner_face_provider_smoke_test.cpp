#include "owner_face_verification_provider.hpp"
#include "test_require.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <span>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

using namespace sovereign::identity;

namespace
{
class FixedFaceKey final : public FaceTemplateKeyProvider
{
public:
    bool ReadKey(std::array<std::uint8_t, 32>& key) const override
    {
        for (std::size_t i = 0; i < key.size(); ++i)
            key[i] = static_cast<std::uint8_t>(0x80U + i);
        return true;
    }
};

class FakeFaceMatcher final : public OwnerFaceMatcher
{
public:
    IdentityError Open() override { ready_ = true; return IdentityError::Ok; }

    Result<OwnerFaceObservation> Analyze(const OwnerFaceFrameView& frame) const override
    {
        ++analyze_calls_;
        Result<OwnerFaceObservation> result;
        if (!ready_ || frame.width != 320 || frame.height != 240 ||
            frame.channels != 3 || frame.pixels.size() != 320U * 240U * 3U)
        {
            result.error = IdentityError::InvalidArgument;
            return result;
        }
        const auto code = frame.pixels[0];
        if (code == 255)
        {
            result.error = IdentityError::InvalidCredential;
            return result;
        }
        switch (code)
        {
            case 1: result.value.yaw_offset = -0.20F; break;
            case 2: result.value.yaw_offset = 0.20F; break;
            case 3: result.value.pitch_offset = -0.12F; break;
            case 4: result.value.pitch_offset = 0.12F; break;
            default: break;
        }
        result.value.detection_confidence = 0.99F;
        result.value.embedding[impostor_ ? 1 : 0] = 1.0F;
        return result;
    }

    Result<double> CosineSimilarity(
        std::span<const float> enrolled,
        const OwnerFaceObservation& observation) const override
    {
        Result<double> result;
        if (enrolled.size() != 128)
        {
            result.error = IdentityError::InvalidArgument;
            return result;
        }
        result.value = enrolled[0] > 0.9F && observation.embedding[0] > 0.9F
            ? 0.95 : 0.05;
        return result;
    }

    bool Ready() const override { return ready_; }
    void SetImpostor(bool value) { impostor_ = value; }
    std::size_t AnalyzeCalls() const { return analyze_calls_; }

private:
    bool ready_{false};
    bool impostor_{false};
    mutable std::size_t analyze_calls_{0};
};

void AppendU32(std::vector<std::uint8_t>& bytes, std::uint32_t value)
{
    bytes.push_back(static_cast<std::uint8_t>(value >> 24U));
    bytes.push_back(static_cast<std::uint8_t>(value >> 16U));
    bytes.push_back(static_cast<std::uint8_t>(value >> 8U));
    bytes.push_back(static_cast<std::uint8_t>(value));
}

void AppendU64(std::vector<std::uint8_t>& bytes, std::uint64_t value)
{
    for (int shift = 56; shift >= 0; shift -= 8)
        bytes.push_back(static_cast<std::uint8_t>(value >> shift));
}

void WriteU32(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint32_t value)
{
    bytes[offset] = static_cast<std::uint8_t>(value >> 24U);
    bytes[offset + 1] = static_cast<std::uint8_t>(value >> 16U);
    bytes[offset + 2] = static_cast<std::uint8_t>(value >> 8U);
    bytes[offset + 3] = static_cast<std::uint8_t>(value);
}

void WriteU64(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint64_t value)
{
    for (int shift = 56; shift >= 0; shift -= 8)
        bytes[offset + static_cast<std::size_t>((56 - shift) / 8)] =
            static_cast<std::uint8_t>(value >> shift);
}

std::vector<std::uint8_t> BuildProof(
    const OwnerFaceChallenge& challenge,
    bool omit_motion = false,
    bool no_face = false)
{
    std::vector<std::uint8_t> proof{'S', 'O', 'F', 'A', 'C', 'E', '0', '2'};
    AppendU32(proof, 2);
    AppendU32(proof, 17);
    const auto nibble = [](char ch) -> std::uint8_t {
        if (ch >= '0' && ch <= '9') return static_cast<std::uint8_t>(ch - '0');
        if (ch >= 'a' && ch <= 'f') return static_cast<std::uint8_t>(ch - 'a' + 10);
        return static_cast<std::uint8_t>(ch - 'A' + 10);
    };
    for (std::size_t i = 0; i < challenge.challenge_id.size(); i += 2)
        proof.push_back(static_cast<std::uint8_t>(
            (nibble(challenge.challenge_id[i]) << 4U) | nibble(challenge.challenge_id[i + 1])));
    constexpr std::size_t frame_bytes = 320U * 240U * 3U;
    for (std::size_t i = 0; i < 17; ++i)
    {
        std::uint8_t code = 0;
        if (i % 2 == 1 && !omit_motion)
            code = static_cast<std::uint8_t>(challenge.actions[(i - 1) / 2]);
        if (no_face && i == 3)
            code = 255;

        AppendU64(proof, 1000U + static_cast<std::uint64_t>(i) * 1000U);
        AppendU32(proof, 320);
        AppendU32(proof, 240);
        AppendU32(proof, 3);
        AppendU32(proof, static_cast<std::uint32_t>(frame_bytes));
        const auto offset = proof.size();
        proof.resize(offset + frame_bytes, 0);
        proof[offset] = code;
    }
    return proof;
}
}

int main()
{
    char directory_template[] = "/tmp/sovereign-owner-face-provider-XXXXXX";
    char* directory = mkdtemp(directory_template);
    REQUIRE(directory != nullptr);
    const std::filesystem::path root(directory);

    FixedFaceKey key;
    OwnerFaceTemplateStore template_store(root / "templates", key);
    FakeFaceMatcher matcher;
    OwnerFaceVerificationConfig config;
    config.similarity_threshold_qualified = true;
    config.minimum_cosine_similarity = 0.70;
    config.evidence_lifetime_seconds = 300;
    std::uint64_t now = 1000;
    LocalOwnerFaceVerificationProvider provider(
        template_store, matcher, config, nullptr, [&now] { return now; });
    REQUIRE(provider.Open() == IdentityError::Ok);
    REQUIRE(provider.Method() == OwnerVerificationMethod::LocalFace);

    constexpr const char* credential = "owner-face-primary";
    auto enrollment = provider.BeginChallenge(
        OwnerFaceChallengePurpose::Enrollment, credential, now);
    REQUIRE(enrollment.Ok());
    REQUIRE(enrollment.value.actions.size() == 8);
    REQUIRE(enrollment.value.challenge_id.size() == 32);
    for (const char digit : enrollment.value.challenge_id)
        REQUIRE((digit >= '0' && digit <= '9') || (digit >= 'a' && digit <= 'f'));
    for (std::size_t i = 0; i < enrollment.value.actions.size(); ++i)
    {
        const auto action = static_cast<std::uint8_t>(enrollment.value.actions[i]);
        REQUIRE(action >= 1 && action <= 4);
        if (i > 0)
            REQUIRE(enrollment.value.actions[i] != enrollment.value.actions[i - 1]);
    }
    auto enrollment_proof = BuildProof(enrollment.value);
    OwnerVerificationRequest enrollment_request{
        credential, enrollment.value.challenge_id, enrollment_proof};
    REQUIRE(provider.Enroll(enrollment_request, now + 1).Ok());
    REQUIRE(provider.IsCredentialActive(credential));
    REQUIRE(template_store.Exists(credential));

    now += 2;
    auto verification = provider.BeginChallenge(
        OwnerFaceChallengePurpose::Verification, credential, now);
    REQUIRE(verification.Ok());
    auto verification_proof = BuildProof(verification.value);
    OwnerVerificationRequest verification_request{
        credential, verification.value.challenge_id, verification_proof};
    auto evidence = provider.Verify(verification_request);
    REQUIRE(evidence.Ok());
    REQUIRE(evidence.value.method == OwnerVerificationMethod::LocalFace);
    REQUIRE(evidence.value.credential_id == credential);
    REQUIRE(evidence.value.expires_at_unix_seconds > now);

    // A challenge is consumed even on success; the exact proof cannot be replayed.
    REQUIRE(provider.Verify(verification_request).error == IdentityError::InvalidCredential);

    now += 1;
    auto replay_target = provider.BeginChallenge(
        OwnerFaceChallengePurpose::Verification, credential, now);
    REQUIRE(replay_target.Ok());
    OwnerVerificationRequest cross_challenge_replay{
        credential, replay_target.value.challenge_id, verification_proof};
    const auto analyze_calls_before_replay = matcher.AnalyzeCalls();
    REQUIRE(provider.Verify(cross_challenge_replay).error == IdentityError::InvalidArgument);
    REQUIRE(matcher.AnalyzeCalls() == analyze_calls_before_replay);

    const auto reject_mutated_proof_before_analysis = [&](const auto& mutate) {
        now += 1;
        auto challenge = provider.BeginChallenge(
            OwnerFaceChallengePurpose::Verification, credential, now);
        if (!challenge.Ok())
            return false;
        auto proof = BuildProof(challenge.value);
        mutate(proof);
        OwnerVerificationRequest request{
            credential, challenge.value.challenge_id, proof};
        const auto calls_before = matcher.AnalyzeCalls();
        const auto rejected = provider.Verify(request).error == IdentityError::InvalidArgument;
        return rejected && matcher.AnalyzeCalls() == calls_before;
    };
    REQUIRE(reject_mutated_proof_before_analysis([](auto& proof) {
        proof[7] = '1';
        WriteU32(proof, 8, 1);
    }));
    REQUIRE(reject_mutated_proof_before_analysis([](auto& proof) { proof.pop_back(); }));
    REQUIRE(reject_mutated_proof_before_analysis([](auto& proof) { proof.push_back(0); }));
    REQUIRE(reject_mutated_proof_before_analysis([](auto& proof) {
        constexpr std::size_t frame_bytes = 320U * 240U * 3U;
        WriteU64(proof, 32 + 24 + frame_bytes, 1000);
    }));
    REQUIRE(reject_mutated_proof_before_analysis([](auto& proof) {
        WriteU32(proof, 32 + 8, 640);
    }));
    REQUIRE(reject_mutated_proof_before_analysis([](auto& proof) {
        proof[16] ^= 0x01U; // Challenge-ID binding mismatch.
    }));
    REQUIRE(reject_mutated_proof_before_analysis([](auto& proof) {
        WriteU64(proof, 32, 0); // First monotonic timestamp must be nonzero.
    }));
    REQUIRE(reject_mutated_proof_before_analysis([](auto& proof) {
        constexpr std::size_t frame_bytes = 320U * 240U * 3U;
        WriteU64(proof, 32 + 24 + frame_bytes, 1249); // 249 ms is too short.
    }));
    REQUIRE(reject_mutated_proof_before_analysis([](auto& proof) {
        constexpr std::size_t frame_bytes = 320U * 240U * 3U;
        WriteU64(proof, 32 + 24 + frame_bytes, 6001); // 5001 ms is too long.
    }));
    REQUIRE(reject_mutated_proof_before_analysis([](auto& proof) {
        constexpr std::size_t frame_stride = 24U + 320U * 240U * 3U;
        for (std::size_t i = 0; i < 17; ++i)
            WriteU64(proof, 32 + i * frame_stride, 1000U + i * 3000U);
        // Every interval is valid, but the total proof duration exceeds 45 seconds.
    }));
    REQUIRE(reject_mutated_proof_before_analysis([](auto& proof) {
        WriteU32(proof, 12, 16); // Exact frame count is part of the packet contract.
    }));
    REQUIRE(reject_mutated_proof_before_analysis([](auto& proof) {
        WriteU32(proof, 32 + 16, 1); // Exact BGR channel count is required.
    }));
    REQUIRE(reject_mutated_proof_before_analysis([](auto& proof) {
        WriteU32(proof, 32 + 20, 320U * 240U * 3U - 1U);
    }));

    const auto accepts_timestamp_boundary = [&](bool maximum_interval) {
        now += 1;
        auto challenge = provider.BeginChallenge(
            OwnerFaceChallengePurpose::Verification, credential, now);
        if (!challenge.Ok())
            return false;
        auto proof = BuildProof(challenge.value);
        constexpr std::size_t frame_bytes = 320U * 240U * 3U;
        constexpr std::size_t frame_stride = 24U + frame_bytes;
        if (maximum_interval)
        {
            for (std::size_t i = 0; i < 17; ++i)
            {
                const auto timestamp = i == 0
                    ? 1000U : 6000U + static_cast<std::uint64_t>(i - 1) * 1000U;
                WriteU64(proof, 32 + i * frame_stride, timestamp);
            }
        }
        else
        {
            WriteU64(proof, 32 + frame_stride, 1250U); // Inclusive 250 ms minimum.
        }
        OwnerVerificationRequest request{
            credential, challenge.value.challenge_id, proof};
        const auto calls_before = matcher.AnalyzeCalls();
        const auto accepted = provider.Verify(request).Ok();
        return accepted && matcher.AnalyzeCalls() == calls_before + 17;
    };
    REQUIRE(accepts_timestamp_boundary(false));
    REQUIRE(accepts_timestamp_boundary(true));

    const auto rejects_liveness_mismatch = [&](bool center_return) {
        now += 1;
        auto challenge = provider.BeginChallenge(
            OwnerFaceChallengePurpose::Verification, credential, now);
        if (!challenge.Ok())
            return false;
        auto proof = BuildProof(challenge.value);
        constexpr std::size_t frame_bytes = 320U * 240U * 3U;
        constexpr std::size_t frame_stride = 24U + frame_bytes;
        if (center_return)
        {
            proof[32 + 2U * frame_stride + 24U] = 1U;
        }
        else
        {
            const auto expected = static_cast<std::uint8_t>(challenge.value.actions[0]);
            const auto opposite = expected == 1U ? 2U :
                expected == 2U ? 1U : expected == 3U ? 4U : 3U;
            proof[32 + frame_stride + 24U] = opposite;
        }
        OwnerVerificationRequest request{
            credential, challenge.value.challenge_id, proof};
        const auto calls_before = matcher.AnalyzeCalls();
        const auto rejected = provider.Verify(request).error == IdentityError::InvalidCredential;
        return rejected && matcher.AnalyzeCalls() == calls_before + 17;
    };
    REQUIRE(rejects_liveness_mismatch(false));
    REQUIRE(rejects_liveness_mismatch(true));

    now += 1;
    auto impostor_challenge = provider.BeginChallenge(
        OwnerFaceChallengePurpose::Verification, credential, now);
    REQUIRE(impostor_challenge.Ok());
    auto impostor_proof = BuildProof(impostor_challenge.value);
    matcher.SetImpostor(true);
    OwnerVerificationRequest impostor_request{
        credential, impostor_challenge.value.challenge_id, impostor_proof};
    REQUIRE(provider.Verify(impostor_request).error == IdentityError::InvalidCredential);
    matcher.SetImpostor(false);

    now += 2;
    auto static_challenge = provider.BeginChallenge(
        OwnerFaceChallengePurpose::Verification, credential, now);
    REQUIRE(static_challenge.Ok());
    auto static_proof = BuildProof(static_challenge.value, true);
    OwnerVerificationRequest static_request{
        credential, static_challenge.value.challenge_id, static_proof};
    REQUIRE(provider.Verify(static_request).error == IdentityError::InvalidCredential);

    now += 2;
    auto no_face_challenge = provider.BeginChallenge(
        OwnerFaceChallengePurpose::Verification, credential, now);
    REQUIRE(no_face_challenge.Ok());
    auto no_face_proof = BuildProof(no_face_challenge.value, false, true);
    OwnerVerificationRequest no_face_request{
        credential, no_face_challenge.value.challenge_id, no_face_proof};
    REQUIRE(provider.Verify(no_face_request).error == IdentityError::InvalidCredential);

    now += 2;
    auto expired = provider.BeginChallenge(
        OwnerFaceChallengePurpose::Verification, credential, now);
    REQUIRE(expired.Ok());
    auto expired_proof = BuildProof(expired.value);
    OwnerVerificationRequest expired_request{
        credential, expired.value.challenge_id, expired_proof};
    now = expired.value.expires_at_unix_seconds;
    REQUIRE(provider.Verify(expired_request).error == IdentityError::InvalidCredential);

    now = std::numeric_limits<std::uint64_t>::max() - 100U;
    auto overflow_challenge = provider.BeginChallenge(
        OwnerFaceChallengePurpose::Verification, credential, now);
    REQUIRE(overflow_challenge.Ok());
    auto overflow_proof = BuildProof(overflow_challenge.value);
    OwnerVerificationRequest overflow_request{
        credential, overflow_challenge.value.challenge_id, overflow_proof};
    const auto analyze_calls_before_overflow = matcher.AnalyzeCalls();
    REQUIRE(provider.Verify(overflow_request).error == IdentityError::InvalidArgument);
    REQUIRE(matcher.AnalyzeCalls() == analyze_calls_before_overflow);

    now += 1;
    auto pending = provider.BeginChallenge(
        OwnerFaceChallengePurpose::Verification, credential, now);
    REQUIRE(pending.Ok());
    REQUIRE(provider.RevokeCredential(credential).Ok());
    REQUIRE(!provider.IsCredentialActive(credential));
    REQUIRE(!template_store.Exists(credential));
    OwnerVerificationRequest revoked_request{
        credential, pending.value.challenge_id, verification_proof};
    REQUIRE(provider.Verify(revoked_request).error == IdentityError::InvalidCredential);
    REQUIRE(provider.BeginChallenge(
        OwnerFaceChallengePurpose::Verification, credential, now).error ==
        IdentityError::NotFound);

    // Unqualified thresholds cannot create new verification challenges or active sessions.
    OwnerFaceVerificationConfig unqualified_config;
    LocalOwnerFaceVerificationProvider unqualified(
        template_store, matcher, unqualified_config);
    REQUIRE(unqualified.Open() == IdentityError::Ok);
    REQUIRE(unqualified.BeginChallenge(
        OwnerFaceChallengePurpose::Verification, credential, now).error ==
        IdentityError::Unauthorized);

    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::cout << "identity_owner_face_provider_smoke_test: PASS (explicit enrollment, randomized pose challenge, challenge-ID binding, timestamp interval/duration bounds, exact frame contract, action/center-return liveness, one-shot and cross-challenge replay denial, malformed-proof rejection before matcher analysis, evidence-expiry overflow denial, impostor/static/no-face/expiry denial, revocation, and threshold gate)\n";
    return 0;
}
