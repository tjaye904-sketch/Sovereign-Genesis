#include "owner_face_verification_provider.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

#include <openssl/crypto.h>

namespace sovereign::identity
{
namespace
{
constexpr std::array<std::uint8_t, 8> kProofMagic{
    'S', 'O', 'F', 'A', 'C', 'E', '0', '2'};
constexpr std::uint32_t kProofVersion = 2;
constexpr std::size_t kFrameCount = 17;
constexpr std::uint32_t kFrameWidth = 320;
constexpr std::uint32_t kFrameHeight = 240;
constexpr std::uint32_t kFrameChannels = 3;
constexpr std::uint32_t kFrameBytes = kFrameWidth * kFrameHeight * kFrameChannels;
constexpr std::size_t kProofHeaderBytes = 32;
constexpr std::size_t kFrameHeaderBytes = 24;
constexpr std::size_t kMaximumProofBytes =
    kProofHeaderBytes + kFrameCount * (kFrameHeaderBytes + kFrameBytes);

std::uint32_t ReadU32(std::span<const std::uint8_t> bytes, std::size_t offset)
{
    return (static_cast<std::uint32_t>(bytes[offset]) << 24U) |
        (static_cast<std::uint32_t>(bytes[offset + 1]) << 16U) |
        (static_cast<std::uint32_t>(bytes[offset + 2]) << 8U) |
        static_cast<std::uint32_t>(bytes[offset + 3]);
}

std::uint64_t ReadU64(std::span<const std::uint8_t> bytes, std::size_t offset)
{
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < 8; ++i)
        value = (value << 8U) | bytes[offset + i];
    return value;
}

std::string HexId(std::span<const std::uint8_t> bytes)
{
    static constexpr char kHex[] = "0123456789abcdef";
    std::string value;
    value.reserve(bytes.size() * 2);
    for (const auto byte : bytes)
    {
        value.push_back(kHex[byte >> 4U]);
        value.push_back(kHex[byte & 0x0fU]);
    }
    return value;
}

bool DecodeChallengeId(const std::string& value, std::array<std::uint8_t, 16>& decoded)
{
    if (value.size() != decoded.size() * 2)
        return false;
    const auto nibble = [](char ch) -> int {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
        if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
        return -1;
    };
    for (std::size_t i = 0; i < decoded.size(); ++i)
    {
        const int high = nibble(value[i * 2]);
        const int low = nibble(value[i * 2 + 1]);
        if (high < 0 || low < 0)
            return false;
        decoded[i] = static_cast<std::uint8_t>((high << 4) | low);
    }
    return true;
}

void ClearObservations(std::vector<OwnerFaceObservation>& observations)
{
    for (auto& observation : observations)
        OPENSSL_cleanse(observation.embedding.data(),
            observation.embedding.size() * sizeof(float));
    observations.clear();
}

struct ObservationWiper
{
    std::vector<OwnerFaceObservation>& observations;
    ~ObservationWiper() { ClearObservations(observations); }
};

struct FloatVectorWiper
{
    std::vector<float>& values;
    ~FloatVectorWiper()
    {
        if (!values.empty())
            OPENSSL_cleanse(values.data(), values.size() * sizeof(float));
    }
};

bool IsFiniteObservation(const OwnerFaceObservation& observation)
{
    return std::isfinite(observation.yaw_offset) &&
        std::isfinite(observation.pitch_offset) &&
        std::isfinite(observation.detection_confidence) &&
        observation.detection_confidence >= 0.90F &&
        std::all_of(observation.embedding.begin(), observation.embedding.end(),
            [](float value) { return std::isfinite(value); });
}

bool IsCenter(const OwnerFaceObservation& observation,
    const OwnerFaceObservation& baseline,
    const OwnerFaceVerificationConfig& config)
{
    return std::abs(observation.yaw_offset - baseline.yaw_offset) <=
            config.maximum_center_yaw_displacement &&
        std::abs(observation.pitch_offset - baseline.pitch_offset) <=
            config.maximum_center_pitch_displacement;
}
} // namespace

LocalOwnerFaceVerificationProvider::LocalOwnerFaceVerificationProvider(
    OwnerFaceTemplateStore& template_store,
    OwnerFaceMatcher& matcher,
    OwnerFaceVerificationConfig config,
    common::SecureRandomBytesProvider random_bytes_provider,
    ClockProvider clock_provider)
    : template_store_(template_store)
    , matcher_(matcher)
    , config_(config)
    , random_bytes_provider_(random_bytes_provider)
    , clock_provider_(std::move(clock_provider))
{
}

IdentityError LocalOwnerFaceVerificationProvider::Open()
{
    if (config_.challenge_lifetime_seconds == 0 ||
        config_.challenge_lifetime_seconds > 120 ||
        config_.evidence_lifetime_seconds == 0 ||
        config_.evidence_lifetime_seconds > 300 ||
        config_.max_pending_challenges == 0 ||
        config_.max_pending_challenges > 64 ||
        !std::isfinite(config_.minimum_cosine_similarity) ||
        config_.minimum_cosine_similarity < 0.0 ||
        config_.minimum_cosine_similarity > 1.0 ||
        !std::isfinite(config_.minimum_yaw_displacement) ||
        !std::isfinite(config_.minimum_pitch_displacement) ||
        !std::isfinite(config_.maximum_center_yaw_displacement) ||
        !std::isfinite(config_.maximum_center_pitch_displacement) ||
        config_.minimum_yaw_displacement <= config_.maximum_center_yaw_displacement ||
        config_.minimum_pitch_displacement <= config_.maximum_center_pitch_displacement ||
        config_.maximum_center_yaw_displacement <= 0.0F ||
        config_.maximum_center_pitch_displacement <= 0.0F)
    {
        return IdentityError::InvalidArgument;
    }
    const auto store_result = template_store_.Open();
    if (store_result != IdentityError::Ok)
        return store_result;
    return matcher_.Open();
}

OwnerVerificationMethod LocalOwnerFaceVerificationProvider::Method() const noexcept
{
    return OwnerVerificationMethod::LocalFace;
}

bool LocalOwnerFaceVerificationProvider::ValidCredentialId(const std::string& id)
{
    if (id.empty() || id.size() > 64)
        return false;
    return std::all_of(id.begin(), id.end(), [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_';
    });
}

Result<OwnerFaceChallenge> LocalOwnerFaceVerificationProvider::BeginChallenge(
    OwnerFaceChallengePurpose purpose,
    const std::string& credential_id,
    std::uint64_t now_unix_seconds)
{
    Result<OwnerFaceChallenge> result;
    if (!ValidCredentialId(credential_id))
    {
        result.error = IdentityError::InvalidArgument;
        return result;
    }
    if (!matcher_.Ready())
    {
        result.error = IdentityError::StorageFailure;
        return result;
    }
    if (purpose == OwnerFaceChallengePurpose::Verification)
    {
        if (!config_.similarity_threshold_qualified)
        {
            result.error = IdentityError::Unauthorized;
            return result;
        }
        if (!template_store_.Exists(credential_id))
        {
            result.error = IdentityError::NotFound;
            return result;
        }
    }
    else if (purpose == OwnerFaceChallengePurpose::Enrollment)
    {
        if (template_store_.Exists(credential_id))
        {
            result.error = IdentityError::AlreadyExists;
            return result;
        }
    }
    else
    {
        result.error = IdentityError::InvalidArgument;
        return result;
    }

    std::array<std::uint8_t, 24> random{};
    if (!common::FillSecureRandomBytes(random, random_bytes_provider_))
    {
        OPENSSL_cleanse(random.data(), random.size());
        result.error = IdentityError::EntropyUnavailable;
        return result;
    }

    OwnerFaceChallenge challenge;
    challenge.challenge_id = HexId(std::span<const std::uint8_t>(random.data(), 16));
    challenge.credential_id = credential_id;
    challenge.purpose = purpose;
    if (now_unix_seconds > std::numeric_limits<std::uint64_t>::max() -
            config_.challenge_lifetime_seconds)
    {
        OPENSSL_cleanse(random.data(), random.size());
        result.error = IdentityError::InvalidArgument;
        return result;
    }
    challenge.expires_at_unix_seconds =
        now_unix_seconds + config_.challenge_lifetime_seconds;
    challenge.actions.reserve(8);
    for (std::size_t i = 0; i < 8; ++i)
    {
        auto action = static_cast<std::uint8_t>((random[16 + i] % 4U) + 1U);
        if (i > 0 && action == static_cast<std::uint8_t>(challenge.actions.back()))
            action = static_cast<std::uint8_t>((action % 4U) + 1U);
        challenge.actions.push_back(static_cast<OwnerFaceAction>(action));
    }
    OPENSSL_cleanse(random.data(), random.size());

    {
        std::lock_guard lock(mutex_);
        for (auto it = pending_challenges_.begin(); it != pending_challenges_.end();)
        {
            if (it->second.public_challenge.expires_at_unix_seconds <= now_unix_seconds)
                it = pending_challenges_.erase(it);
            else
                ++it;
        }
        if (pending_challenges_.size() >= config_.max_pending_challenges)
        {
            result.error = IdentityError::Unauthorized;
            return result;
        }
        if (!pending_challenges_.emplace(
                challenge.challenge_id, ChallengeState{challenge}).second)
        {
            result.error = IdentityError::CryptoFailure;
            return result;
        }
    }
    result.value = std::move(challenge);
    return result;
}

Result<LocalOwnerFaceVerificationProvider::ChallengeState>
LocalOwnerFaceVerificationProvider::TakeChallenge(
    const std::string& challenge_id,
    const std::string& credential_id,
    OwnerFaceChallengePurpose purpose,
    std::uint64_t now_unix_seconds)
{
    Result<ChallengeState> result;
    std::lock_guard lock(mutex_);
    const auto it = pending_challenges_.find(challenge_id);
    if (it == pending_challenges_.end())
    {
        result.error = IdentityError::InvalidCredential;
        return result;
    }
    const auto state = it->second;
    pending_challenges_.erase(it); // Consume before processing; all attempts are one-shot.
    if (state.public_challenge.credential_id != credential_id ||
        state.public_challenge.purpose != purpose ||
        state.public_challenge.expires_at_unix_seconds <= now_unix_seconds)
    {
        result.error = IdentityError::InvalidCredential;
        return result;
    }
    result.value = state;
    return result;
}

Result<std::vector<LocalOwnerFaceVerificationProvider::ProofFrame>>
LocalOwnerFaceVerificationProvider::ParseProof(
    std::span<const std::uint8_t> proof,
    const std::string& expected_challenge_id) const
{
    Result<std::vector<ProofFrame>> result;
    std::array<std::uint8_t, 16> expected_challenge_bytes{};
    if (proof.size() < kProofHeaderBytes || proof.size() > kMaximumProofBytes ||
        !std::equal(kProofMagic.begin(), kProofMagic.end(), proof.begin()) ||
        ReadU32(proof, 8) != kProofVersion ||
        ReadU32(proof, 12) != kFrameCount ||
        !DecodeChallengeId(expected_challenge_id, expected_challenge_bytes) ||
        !std::equal(expected_challenge_bytes.begin(), expected_challenge_bytes.end(),
            proof.begin() + static_cast<std::ptrdiff_t>(kProofHeaderBytes - expected_challenge_bytes.size())))
    {
        result.error = IdentityError::InvalidArgument;
        return result;
    }

    std::size_t offset = kProofHeaderBytes;
    result.value.reserve(kFrameCount);
    std::uint64_t previous_timestamp = 0;
    for (std::size_t i = 0; i < kFrameCount; ++i)
    {
        if (proof.size() - offset < kFrameHeaderBytes)
        {
            result.error = IdentityError::InvalidArgument;
            return result;
        }
        const auto timestamp = ReadU64(proof, offset);
        const auto width = ReadU32(proof, offset + 8);
        const auto height = ReadU32(proof, offset + 12);
        const auto channels = ReadU32(proof, offset + 16);
        const auto data_size = ReadU32(proof, offset + 20);
        offset += kFrameHeaderBytes;

        if ((i == 0 && timestamp == 0) ||
            width != kFrameWidth || height != kFrameHeight ||
            channels != kFrameChannels || data_size != kFrameBytes ||
            proof.size() - offset < data_size ||
            (i > 0 && (timestamp <= previous_timestamp ||
                timestamp - previous_timestamp < 250 ||
                timestamp - previous_timestamp > 5000)))
        {
            result.error = IdentityError::InvalidArgument;
            return result;
        }
        result.value.push_back(ProofFrame{
            .monotonic_milliseconds = timestamp,
            .frame = OwnerFaceFrameView{
                .width = static_cast<int>(width),
                .height = static_cast<int>(height),
                .channels = static_cast<int>(channels),
                .pixels = proof.subspan(offset, data_size)}});
        previous_timestamp = timestamp;
        offset += data_size;
    }
    if (offset != proof.size() ||
        result.value.back().monotonic_milliseconds -
            result.value.front().monotonic_milliseconds > 45000)
    {
        result.error = IdentityError::InvalidArgument;
        result.value.clear();
    }
    return result;
}

Result<std::vector<OwnerFaceObservation>>
LocalOwnerFaceVerificationProvider::AnalyzeProof(
    std::span<const std::uint8_t> proof,
    const std::string& expected_challenge_id) const
{
    Result<std::vector<OwnerFaceObservation>> result;
    auto frames = ParseProof(proof, expected_challenge_id);
    if (!frames.Ok())
    {
        result.error = frames.error;
        return result;
    }
    result.value.reserve(frames.value.size());
    for (const auto& frame : frames.value)
    {
        auto observation = matcher_.Analyze(frame.frame);
        if (!observation.Ok() || !IsFiniteObservation(observation.value))
        {
            result.error = observation.Ok()
                ? IdentityError::InvalidCredential : observation.error;
            ClearObservations(result.value);
            return result;
        }
        result.value.push_back(std::move(observation.value));
    }
    return result;
}

bool LocalOwnerFaceVerificationProvider::PassesLiveness(
    const std::vector<OwnerFaceObservation>& observations,
    const OwnerFaceChallenge& challenge) const
{
    if (observations.size() != 17 || challenge.actions.size() != 8)
        return false;
    const auto& baseline = observations.front();
    for (std::size_t i = 0; i < challenge.actions.size(); ++i)
    {
        const auto& action = observations[1 + i * 2];
        const auto& center = observations[2 + i * 2];
        bool action_passed = false;
        switch (challenge.actions[i])
        {
            case OwnerFaceAction::TurnScreenLeft:
                action_passed = action.yaw_offset <=
                    baseline.yaw_offset - config_.minimum_yaw_displacement;
                break;
            case OwnerFaceAction::TurnScreenRight:
                action_passed = action.yaw_offset >=
                    baseline.yaw_offset + config_.minimum_yaw_displacement;
                break;
            case OwnerFaceAction::TiltUp:
                action_passed = action.pitch_offset <=
                    baseline.pitch_offset - config_.minimum_pitch_displacement;
                break;
            case OwnerFaceAction::TiltDown:
                action_passed = action.pitch_offset >=
                    baseline.pitch_offset + config_.minimum_pitch_displacement;
                break;
        }
        if (!action_passed || !IsCenter(center, baseline, config_))
            return false;
    }
    return IsCenter(observations.back(), baseline, config_);
}

Result<void> LocalOwnerFaceVerificationProvider::Enroll(
    const OwnerVerificationRequest& request,
    std::uint64_t now_unix_seconds)
{
    Result<void> result;
    if (!ValidCredentialId(request.credential_id) || request.challenge_id.empty() ||
        request.proof.empty())
    {
        result.error = IdentityError::InvalidArgument;
        return result;
    }
    auto challenge = TakeChallenge(request.challenge_id, request.credential_id,
        OwnerFaceChallengePurpose::Enrollment, now_unix_seconds);
    if (!challenge.Ok())
    {
        result.error = challenge.error;
        return result;
    }
    if (template_store_.Exists(request.credential_id))
    {
        result.error = IdentityError::AlreadyExists;
        return result;
    }
    auto observations = AnalyzeProof(request.proof, challenge.value.public_challenge.challenge_id);
    ObservationWiper observation_wiper{observations.value};
    if (!observations.Ok() ||
        !PassesLiveness(observations.value, challenge.value.public_challenge))
    {
        result.error = observations.Ok()
            ? IdentityError::InvalidCredential : observations.error;
        return result;
    }

    OwnerFaceTemplate face_template;
    face_template.model_id = OpenCvOwnerFaceMatcher::kModelVersion;
    face_template.created_unix_seconds = now_unix_seconds;
    face_template.embedding.assign(128, 0.0F);
    FloatVectorWiper face_template_wiper{face_template.embedding};
    for (const auto& observation : observations.value)
    {
        for (std::size_t i = 0; i < face_template.embedding.size(); ++i)
            face_template.embedding[i] += observation.embedding[i];
    }
    double norm_squared = 0.0;
    for (auto& component : face_template.embedding)
    {
        component /= static_cast<float>(observations.value.size());
        norm_squared += static_cast<double>(component) * component;
    }
    const double norm = std::sqrt(norm_squared);
    if (!std::isfinite(norm) || norm < 1e-6)
    {
        result.error = IdentityError::CryptoFailure;
        return result;
    }
    for (auto& component : face_template.embedding)
        component = static_cast<float>(component / norm);

    result = template_store_.Store(request.credential_id, face_template);
    return result;
}

Result<OwnerVerificationEvidence> LocalOwnerFaceVerificationProvider::Verify(
    const OwnerVerificationRequest& request)
{
    Result<OwnerVerificationEvidence> result;
    if (!ValidCredentialId(request.credential_id) || request.challenge_id.empty() ||
        request.proof.empty())
    {
        result.error = IdentityError::InvalidArgument;
        return result;
    }
    const auto now = NowUnixSeconds();
    auto challenge = TakeChallenge(request.challenge_id, request.credential_id,
        OwnerFaceChallengePurpose::Verification, now);
    if (!challenge.Ok())
    {
        result.error = challenge.error;
        return result;
    }
    if (now > std::numeric_limits<std::uint64_t>::max() -
            config_.evidence_lifetime_seconds)
    {
        result.error = IdentityError::InvalidArgument;
        return result;
    }
    if (!config_.similarity_threshold_qualified)
    {
        result.error = IdentityError::Unauthorized;
        return result;
    }
    auto stored = template_store_.Load(request.credential_id);
    if (!stored.Ok())
    {
        result.error = stored.error;
        return result;
    }
    FloatVectorWiper stored_embedding_wiper{stored.value.embedding};
    if (stored.value.model_id != OpenCvOwnerFaceMatcher::kModelVersion ||
        stored.value.embedding.size() != 128)
    {
        result.error = IdentityError::CryptoFailure;
        return result;
    }
    auto observations = AnalyzeProof(request.proof, challenge.value.public_challenge.challenge_id);
    ObservationWiper observation_wiper{observations.value};
    if (!observations.Ok() ||
        !PassesLiveness(observations.value, challenge.value.public_challenge))
    {
        result.error = observations.Ok()
            ? IdentityError::InvalidCredential : observations.error;
        return result;
    }

    std::size_t accepted_frames = 0;
    bool action_frames_passed = true;
    for (std::size_t i = 0; i < observations.value.size(); ++i)
    {
        auto score = matcher_.CosineSimilarity(stored.value.embedding, observations.value[i]);
        if (!score.Ok() || !std::isfinite(score.value))
        {
            action_frames_passed = false;
            break;
        }
        const bool passed = score.value >= config_.minimum_cosine_similarity;
        if (passed)
            ++accepted_frames;
        if (i % 2 == 1 && !passed)
            action_frames_passed = false;
    }
    if (!action_frames_passed || accepted_frames < 11)
    {
        result.error = IdentityError::InvalidCredential;
        return result;
    }

    result.value.method = OwnerVerificationMethod::LocalFace;
    result.value.credential_id = request.credential_id;
    result.value.verified_at_unix_seconds = now;
    result.value.expires_at_unix_seconds = now + config_.evidence_lifetime_seconds;
    result.value.assurance_version = "yunet-sface-active-pose-v1";
    result.value.event_id = request.challenge_id;
    result.error = IdentityError::Ok;
    return result;
}

bool LocalOwnerFaceVerificationProvider::IsCredentialActive(
    const std::string& credential_id) const
{
    return config_.similarity_threshold_qualified &&
        template_store_.Exists(credential_id);
}

Result<void> LocalOwnerFaceVerificationProvider::RevokeCredential(
    const std::string& credential_id)
{
    Result<void> result;
    if (!ValidCredentialId(credential_id))
    {
        result.error = IdentityError::InvalidArgument;
        return result;
    }
    result = template_store_.Revoke(credential_id);
    if (!result.Ok())
        return result;
    std::lock_guard lock(mutex_);
    for (auto it = pending_challenges_.begin(); it != pending_challenges_.end();)
    {
        if (it->second.public_challenge.credential_id == credential_id)
            it = pending_challenges_.erase(it);
        else
            ++it;
    }
    return result;
}

std::uint64_t LocalOwnerFaceVerificationProvider::NowUnixSeconds() const
{
    if (clock_provider_)
        return clock_provider_();
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(now).count());
}

} // namespace sovereign::identity
