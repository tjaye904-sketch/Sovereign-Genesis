#include "sovereign_host.hpp"
#include "mission_control_control.hpp"
#include "test_require.hpp"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

using namespace sovereign::product;

namespace
{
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

std::vector<std::uint8_t> BuildTransportProof(const std::string& challenge_id)
{
    std::vector<std::uint8_t> proof{'S', 'O', 'F', 'A', 'C', 'E', '0', '2'};
    AppendU32(proof, 2);
    AppendU32(proof, 17);
    const auto nibble = [](char ch) -> std::uint8_t {
        if (ch >= '0' && ch <= '9') return static_cast<std::uint8_t>(ch - '0');
        if (ch >= 'a' && ch <= 'f') return static_cast<std::uint8_t>(ch - 'a' + 10);
        if (ch >= 'A' && ch <= 'F') return static_cast<std::uint8_t>(ch - 'A' + 10);
        return 0;
    };
    for (std::size_t i = 0; i + 1 < challenge_id.size(); i += 2)
        proof.push_back(static_cast<std::uint8_t>(
            (nibble(challenge_id[i]) << 4U) | nibble(challenge_id[i + 1])));
    constexpr std::size_t frame_bytes = 320U * 240U * 3U;
    for (std::size_t i = 0; i < 17; ++i)
    {
        AppendU64(proof, 1000U + static_cast<std::uint64_t>(i) * 1000U);
        AppendU32(proof, 320);
        AppendU32(proof, 240);
        AppendU32(proof, 3);
        AppendU32(proof, static_cast<std::uint32_t>(frame_bytes));
        proof.resize(proof.size() + frame_bytes, 0);
    }
    return proof;
}

std::string HexEncode(const std::vector<std::uint8_t>& bytes)
{
    static constexpr char hex[] = "0123456789abcdef";
    std::string encoded;
    encoded.reserve(bytes.size() * 2);
    for (const auto byte : bytes)
    {
        encoded.push_back(hex[byte >> 4U]);
        encoded.push_back(hex[byte & 0x0fU]);
    }
    return encoded;
}
} // namespace

int main()
{
    const char* yunet = std::getenv("SOVEREIGN_FACE_YUNET_MODEL");
    const char* sface = std::getenv("SOVEREIGN_FACE_SFACE_MODEL");
    REQUIRE(yunet != nullptr && yunet[0] != '\0');
    REQUIRE(sface != nullptr && sface[0] != '\0');

    const auto root = std::filesystem::temp_directory_path() /
        "sovereign_host_face_provider_smoke";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);
    REQUIRE(!ec);

    const auto key_path = root / "owner-face-template-key";
    std::array<std::uint8_t, 32> key{};
    for (std::size_t i = 0; i < key.size(); ++i)
        key[i] = static_cast<std::uint8_t>(0x31U + i);
    {
        std::ofstream key_file(key_path, std::ios::binary);
        REQUIRE(key_file.good());
        key_file.write(reinterpret_cast<const char*>(key.data()),
            static_cast<std::streamsize>(key.size()));
        REQUIRE(key_file.good());
    }
    REQUIRE(::chmod(key_path.c_str(), 0600) == 0);

    HostConfig config;
    config.data_root = root / "data";
    config.owner_face_verification_enabled = true;
    config.owner_face_template_key_file = key_path;
    config.owner_face_yunet_model = yunet;
    config.owner_face_sface_model = sface;
    config.owner_face_minimum_cosine_similarity = 0.45;
    config.owner_face_similarity_threshold_qualified = false;

    SovereignHost host(config);
    REQUIRE(host.Open());
    REQUIRE(host.IsOpen());
    REQUIRE(host.OwnerFaceVerificationReady());

    REQUIRE(host.Identity().BootstrapOwner("owner", "owner-secret").Ok());
    REQUIRE(host.Capabilities().SetLockState("host.camera",
        sovereign::capability::CapabilityLockState::Unlocked).Ok());
    REQUIRE(host.Capabilities().SetEnabled("host.camera", true).Ok());
    auto owner_session = host.Identity().Authenticate("owner", "owner-secret");
    REQUIRE(owner_session.Ok());

    // The desktop IPC identity is separate from the daemon service identity.
    // It may invoke only the narrow camera/Owner-face operation set.
    const uid_t desktop_uid = static_cast<uid_t>(::geteuid() + 1);
    const auto desktop_gid = static_cast<gid_t>(::getegid() + 1);
    const auto camera_gate = sovereign::daemon::HandleMissionControlControlRequest(
        "camera-capability-check", desktop_uid, desktop_gid, host, nullptr, desktop_uid);
    REQUIRE(camera_gate.find("peer_credentials_rejected") == std::string::npos);
    REQUIRE(camera_gate.find("\"allowed\":true") != std::string::npos);

    const auto owner_session_hex = sovereign::ToHex(owner_session.value.id.bytes);
    const auto enrollment_preflight = sovereign::daemon::HandleMissionControlControlRequest(
        "owner-face-enrollment-preflight " + owner_session_hex + " owner-face-primary",
        desktop_uid, desktop_gid, host, nullptr, desktop_uid);
    REQUIRE(enrollment_preflight.find("peer_credentials_rejected") == std::string::npos);
    REQUIRE(enrollment_preflight.find("camera_capability_denied") != std::string::npos ||
        enrollment_preflight.find("true") != std::string::npos);

    const auto enrollment_ipc = sovereign::daemon::HandleMissionControlControlRequest(
        "owner-face-enrollment-challenge " + owner_session_hex + " owner-face-primary",
        desktop_uid, desktop_gid, host, nullptr, desktop_uid);
    REQUIRE(enrollment_ipc.find("peer_credentials_rejected") == std::string::npos);
    REQUIRE(enrollment_ipc.find("camera_capability_denied") != std::string::npos ||
        enrollment_ipc.find("challenge_id") != std::string::npos);

    const auto unrelated_ipc = sovereign::daemon::HandleMissionControlControlRequest(
        "daemon-status", desktop_uid, desktop_gid, host, nullptr, desktop_uid);
    REQUIRE(unrelated_ipc.find("peer_credentials_rejected") != std::string::npos);

    const auto unknown_face_ipc = sovereign::daemon::HandleMissionControlControlRequest(
        "owner-face-admin-reset", desktop_uid, desktop_gid, host, nullptr, desktop_uid);
    REQUIRE(unknown_face_ipc.find("peer_credentials_rejected") != std::string::npos);

    const auto untrusted_ipc = sovereign::daemon::HandleMissionControlControlRequest(
        "camera-capability-check", static_cast<uid_t>(desktop_uid + 1),
        desktop_gid, host, nullptr, desktop_uid);
    REQUIRE(untrusted_ipc.find("peer_credentials_rejected") != std::string::npos);

    auto enrollment = host.Identity().BeginOwnerFaceEnrollmentChallenge(
        owner_session.value.id, "owner-face-primary");
    REQUIRE(enrollment.Ok());
    REQUIRE(enrollment.value.actions.size() == 8);

    // Exercise the complete bounded text IPC proof path with a synthetic 17-frame
    // packet. The blank frames must fail face matching, but they must reach Core
    // rather than being rejected by the proof-size/hex decoder.
    auto transport_challenge = host.Identity().BeginOwnerFaceEnrollmentChallenge(
        owner_session.value.id, "owner-face-transport-probe");
    REQUIRE(transport_challenge.Ok());
    const auto transport_proof = BuildTransportProof(transport_challenge.value.challenge_id);
    REQUIRE(transport_proof.size() < 5U * 1024U * 1024U);
    const auto transport_proof_hex = HexEncode(transport_proof);
    REQUIRE(transport_proof_hex.size() < 8U * 1024U * 1024U);
    const auto transport_proof_response = sovereign::daemon::HandleMissionControlControlRequest(
        "owner-face-enrollment-proof " + owner_session_hex + " owner-face-transport-probe "
            + transport_challenge.value.challenge_id + " " + transport_proof_hex,
        desktop_uid, desktop_gid, host, nullptr, desktop_uid);
    REQUIRE(transport_proof_response.find("invalid_owner_face_proof_encoding") == std::string::npos);
    REQUIRE(transport_proof_response.find("owner_face_enrollment_failed") != std::string::npos);

    // The provider loads its local models and encrypted store, but an unqualified
    // threshold must never create a face verification challenge or Owner session.
    REQUIRE(host.Identity().BeginOwnerFaceVerificationChallenge(
        "owner-face-primary").error == sovereign::identity::IdentityError::Unauthorized);

    host.Close();
    REQUIRE(!host.IsOpen());
    std::filesystem::remove_all(root, ec);
    std::cout << "sovereign_host_face_provider_smoke_test: PASS (Nix model loading, systemd credential key reader, 17-frame 7.8 MB proof-hex IPC decode, Owner enrollment API, threshold fail-closed; no camera access)\n";
    return 0;
}
