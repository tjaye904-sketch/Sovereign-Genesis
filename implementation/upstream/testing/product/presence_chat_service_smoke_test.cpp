#include "presence_chat_service.hpp"
#include "mission_control_control.hpp"
#include "sovereign_host.hpp"
#include "metric_store.hpp"
#include "test_require.hpp"

#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <utility>

#include <unistd.h>

namespace
{

sovereign::observability::MetricEnvelope DiagnosticMetric(
    std::string id,
    sovereign::observability::MetricCategory category,
    sovereign::observability::MetricKind kind,
    double value,
    sovereign::observability::MetricRetentionClass retention =
        sovereign::observability::MetricRetentionClass::Transient,
    std::string workspace_id = {},
    std::string session_id = {})
{
    using namespace sovereign::observability;
    MetricEnvelope metric;
    metric.metric_id = std::move(id);
    metric.category = category;
    metric.kind = kind;
    metric.value = value;
    metric.unit = kind == MetricKind::Counter ? "count" : "boolean";
    metric.source_id = "test.mission_control";
    metric.source_version = "1";
    metric.provenance_ref = "test:mission-control-observability";
    metric.scope_type = workspace_id.empty() ? MetricScopeType::Host : MetricScopeType::Workspace;
    metric.scope_id = workspace_id.empty() ? "test-host" : workspace_id;
    metric.workspace_id = std::move(workspace_id);
    metric.session_id = std::move(session_id);
    metric.timestamp_unix_ms = 1735689600000ULL;
    metric.confidence = 1.0;
    metric.quality = MetricQuality::Measured;
    metric.retention = retention;
    return metric;
}

} // namespace

int main()
{
    const auto plain_reply = sovereign::daemon::SanitizePresenceChatResponse(
        "Sovereign local chat test passed.", "stop");
    REQUIRE(plain_reply.has_value());
    REQUIRE(*plain_reply == "Sovereign local chat test passed.");

    const auto labelled_reply = sovereign::daemon::SanitizePresenceChatResponse(
        R"(Final Answer:
Sovereign is online.)", "stop");
    REQUIRE(labelled_reply.has_value());
    REQUIRE(*labelled_reply == "Sovereign is online.");

    const auto reasoning_then_final = sovereign::daemon::SanitizePresenceChatResponse(
        R"(Thinking Process:
private deliberation
Final Answer:
Sovereign is online.)", "stop");
    REQUIRE(reasoning_then_final.has_value());
    REQUIRE(*reasoning_then_final == "Sovereign is online.");

    REQUIRE(!sovereign::daemon::SanitizePresenceChatResponse(
        R"(Thinking Process:
private deliberation without a final answer.)", "stop").has_value());
    REQUIRE(!sovereign::daemon::SanitizePresenceChatResponse(
        R"(Analysis:
private deliberation without a final answer.)", "stop").has_value());
    REQUIRE(!sovereign::daemon::SanitizePresenceChatResponse(
        "<think>private deliberation", "stop").has_value());

    const auto tagged_reply = sovereign::daemon::SanitizePresenceChatResponse(
        "<think>private deliberation</think>Final Answer: Safe reply.", "stop");
    REQUIRE(tagged_reply.has_value());
    REQUIRE(*tagged_reply == "Safe reply.");

    REQUIRE(!sovereign::daemon::SanitizePresenceChatResponse(
        "Sovereign is online.", "length").has_value());

    // Keep the idle-policy assertion independent of the host/container timezone.
    REQUIRE(::setenv("TZ", "UTC-12", 1) == 0);
    ::tzset();

    const auto root = std::filesystem::temp_directory_path() /
        ("sovereign_presence_chat_service_" + std::to_string(::getpid()));
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);
    REQUIRE(!ec);

    sovereign::product::HostConfig config;
    config.data_root = root / "data";
    sovereign::product::SovereignHost host(config);
    REQUIRE(host.Open());
    REQUIRE(host.IsOpen());

    {
        sovereign::daemon::PresenceChatService service(host);

        const uid_t service_uid = ::geteuid();
        const auto service_gid = ::getegid();

        const auto doctor_wrong_peer = sovereign::daemon::HandleMissionControlControlRequest(
            "doctor-status", service_uid + 1, service_gid, host, &service, service_uid);
        REQUIRE(doctor_wrong_peer.find("peer_credentials_rejected") != std::string::npos);

        using sovereign::observability::MetricCategory;
        using sovereign::observability::MetricKind;
        using sovereign::observability::MetricRetentionClass;
        using sovereign::observability::MetricScopeType;
        REQUIRE(host.Metrics().Publish(DiagnosticMetric(
            "audit.append.failures", MetricCategory::Error, MetricKind::Counter, 1.0)).Ok());
        REQUIRE(host.Metrics().Publish(DiagnosticMetric(
            "host.resources.health", MetricCategory::Health, MetricKind::State, 1.0)).Ok());
        auto adapter_selection = DiagnosticMetric(
            "adapter.selection.success", MetricCategory::Adapter, MetricKind::State, 1.0);
        REQUIRE(host.Metrics().Publish(std::move(adapter_selection)).Ok());
        auto adapter_identity = DiagnosticMetric(
            "adapter.discovery.provider_eligible", MetricCategory::Adapter, MetricKind::State, 1.0);
        adapter_identity.scope_type = MetricScopeType::Adapter;
        adapter_identity.scope_id = "private-adapter-id";
        REQUIRE(host.Metrics().Publish(std::move(adapter_identity)).Ok());
        REQUIRE(host.Metrics().Publish(DiagnosticMetric(
            "host.cpu.utilization", MetricCategory::HostResource, MetricKind::Ratio, 0.25,
            MetricRetentionClass::Transient, {}, {})).Ok());
        auto unsafe_unit = DiagnosticMetric(
            "host.cpu.utilization", MetricCategory::HostResource, MetricKind::Ratio, 0.5);
        unsafe_unit.unit = "private-unit-secret";
        REQUIRE(host.Metrics().Publish(std::move(unsafe_unit)).Ok());
        REQUIRE(host.Metrics().Publish(DiagnosticMetric(
            "tool.errors", MetricCategory::Tool, MetricKind::Counter, 99.0,
            MetricRetentionClass::Session, "workspace-secret", "session-secret")).Ok());
        REQUIRE(host.Metrics().Publish(DiagnosticMetric(
            "private.raw.payload", MetricCategory::Error, MetricKind::Counter, 100.0)).Ok());
        sovereign::audit::AuditEntry diagnostics_audit_probe;
        diagnostics_audit_probe.category = "test";
        diagnostics_audit_probe.action = "mission_control_diagnostics_probe";
        diagnostics_audit_probe.subject = "fixture";
        diagnostics_audit_probe.detail = "test-only audit payload";
        REQUIRE(host.Audit().Append(diagnostics_audit_probe).Ok());

        const auto audit_entries_before_doctor = host.Audit().List(100);
        REQUIRE(audit_entries_before_doctor.Ok());
        const auto doctor_response = sovereign::daemon::HandleMissionControlControlRequest(
            "doctor-status", service_uid, service_gid, host, &service, service_uid);
        REQUIRE(doctor_response.find(R"("observability":{")") != std::string::npos);
        REQUIRE(doctor_response.find(R"("id":"audit.chain.integrity")") != std::string::npos);
        REQUIRE(doctor_response.find(R"("id":"audit.append.failures")") != std::string::npos);
        REQUIRE(doctor_response.find(R"("id":"host.resources.health")") != std::string::npos);
        REQUIRE(doctor_response.find(R"("id":"adapter.selection.success")") != std::string::npos);
        REQUIRE(doctor_response.find("adapter.discovery.provider_eligible") == std::string::npos);
        REQUIRE(doctor_response.find("private-adapter-id") == std::string::npos);
        REQUIRE(doctor_response.find(R"("unit":"unknown")") != std::string::npos);
        REQUIRE(doctor_response.find("private-unit-secret") == std::string::npos);
        REQUIRE(doctor_response.find(R"("retained_total":1)") != std::string::npos);
        REQUIRE(doctor_response.find(R"("name":"host_resource_collector_health","ok":true)") != std::string::npos);
        REQUIRE(doctor_response.find("tool.errors") == std::string::npos);
        REQUIRE(doctor_response.find("private.raw.payload") == std::string::npos);
        REQUIRE(doctor_response.find("session-secret") == std::string::npos);
        REQUIRE(doctor_response.find("workspace-secret") == std::string::npos);
        REQUIRE(doctor_response.find("test.mission_control") == std::string::npos);
        REQUIRE(doctor_response.find("test:mission-control-observability") == std::string::npos);
        REQUIRE(doctor_response.find("test-host") == std::string::npos);
        REQUIRE(doctor_response.find("scope_id") == std::string::npos);
        REQUIRE(doctor_response.find("source_id") == std::string::npos);
        REQUIRE(doctor_response.find("workspace_id") == std::string::npos);
        REQUIRE(doctor_response.find("session_id") == std::string::npos);
        const auto audit_entries_after_doctor = host.Audit().List(100);
        REQUIRE(audit_entries_after_doctor.Ok());
        REQUIRE(audit_entries_after_doctor.value.size() == audit_entries_before_doctor.value.size());
        REQUIRE(doctor_response.find("mission_control_diagnostics_probe") == std::string::npos);
        REQUIRE(doctor_response.find("test-only audit payload") == std::string::npos);

        const auto audit_data_path = host.DataRoot() / "audit" / "audit.dat";
        std::ifstream audit_input(audit_data_path, std::ios::binary);
        REQUIRE(audit_input.good());
        const std::string audit_original(
            (std::istreambuf_iterator<char>(audit_input)), std::istreambuf_iterator<char>());
        REQUIRE(!audit_original.empty());
        std::string audit_tampered = audit_original;
        audit_tampered[0] = audit_tampered[0] == 'x' ? 'y' : 'x';
        {
            std::ofstream audit_output(audit_data_path, std::ios::binary | std::ios::trunc);
            REQUIRE(audit_output.good());
            audit_output << audit_tampered;
            REQUIRE(audit_output.good());
        }
        const auto corrupted_audit_doctor_response = sovereign::daemon::HandleMissionControlControlRequest(
            "doctor-status", service_uid, service_gid, host, &service, service_uid);
        REQUIRE(corrupted_audit_doctor_response.find(R"("all_ok":false)") != std::string::npos);
        REQUIRE(corrupted_audit_doctor_response.find(
            R"("name":"audit_chain_intact","ok":false,"detail":"chain_error")") != std::string::npos);
        REQUIRE(corrupted_audit_doctor_response.find(R"("id":"audit.chain.errors")") != std::string::npos);
        {
            std::ofstream audit_restore(audit_data_path, std::ios::binary | std::ios::trunc);
            REQUIRE(audit_restore.good());
            audit_restore << audit_original;
            REQUIRE(audit_restore.good());
        }
        const auto restored_audit_doctor_response = sovereign::daemon::HandleMissionControlControlRequest(
            "doctor-status", service_uid, service_gid, host, &service, service_uid);
        REQUIRE(restored_audit_doctor_response.find(
            R"("name":"audit_chain_intact","ok":true,"detail":"verified")") != std::string::npos);

        REQUIRE(host.Metrics().Publish(DiagnosticMetric(
            "host.resources.health", MetricCategory::Health, MetricKind::State, 0.0)).Ok());
        const auto degraded_doctor_response = sovereign::daemon::HandleMissionControlControlRequest(
            "doctor-status", service_uid, service_gid, host, &service, service_uid);
        REQUIRE(degraded_doctor_response.find(R"("all_ok":false)") != std::string::npos);
        REQUIRE(degraded_doctor_response.find(R"("name":"host_resource_collector_health","ok":false,"detail":"degraded")") != std::string::npos);

        const auto disabled = sovereign::daemon::HandleMissionControlControlRequest(
            "presence-visual-activity true", service_uid, service_gid,
            host, &service, service_uid);
        REQUIRE(disabled.find("presence_greeting_disabled") != std::string::npos);

        const auto preflight_denied = sovereign::daemon::HandleMissionControlControlRequest(
            "presence-visual-preflight", service_uid, service_gid,
            host, &service, service_uid);
        REQUIRE(preflight_denied.find("camera_capability_denied") != std::string::npos);

        const auto missing_permission = sovereign::daemon::HandleMissionControlControlRequest(
            "presence-visual-enable on false", service_uid, service_gid,
            host, &service, service_uid);
        REQUIRE(missing_permission.find("camera_permission_required") != std::string::npos);

        const auto locked_capability = sovereign::daemon::HandleMissionControlControlRequest(
            "presence-visual-enable on true", service_uid, service_gid,
            host, &service, service_uid);
        REQUIRE(locked_capability.find("camera_capability_denied") != std::string::npos);

        REQUIRE(host.Capabilities().SetLockState(
            "host.camera", sovereign::capability::CapabilityLockState::Unlocked).Ok());
        REQUIRE(host.Capabilities().SetEnabled("host.camera", true).Ok());

        const auto preflight_allowed = sovereign::daemon::HandleMissionControlControlRequest(
            "presence-visual-preflight", service_uid, service_gid,
            host, &service, service_uid);
        REQUIRE(preflight_allowed.find(R"("allowed":true)") != std::string::npos);

        const auto face_preflight_unavailable = sovereign::daemon::HandleMissionControlControlRequest(
            "owner-face-verification-preflight owner-face-primary",
            service_uid, service_gid, host, &service, service_uid);
        REQUIRE(face_preflight_unavailable.find("owner_face_verification_not_ready") !=
                std::string::npos);

        const auto face_preflight_wrong_peer = sovereign::daemon::HandleMissionControlControlRequest(
            "owner-face-verification-preflight owner-face-primary",
            service_uid + 1, service_gid, host, &service, service_uid);
        REQUIRE(face_preflight_wrong_peer.find("peer_credentials_rejected") !=
                std::string::npos);

        const auto enabled = sovereign::daemon::HandleMissionControlControlRequest(
            "presence-visual-enable on true", service_uid, service_gid,
            host, &service, service_uid);
        REQUIRE(enabled.find(R"("ok":true)") != std::string::npos);
        REQUIRE(enabled.find(R"("enabled":true)") != std::string::npos);

        const auto owner_status_unverified = sovereign::daemon::HandleMissionControlControlRequest(
            "presence-owner-face-status", service_uid, service_gid,
            host, &service, service_uid);
        REQUIRE(owner_status_unverified.find(R"("active":false)") != std::string::npos);

        const auto owner_status_wrong_peer = sovereign::daemon::HandleMissionControlControlRequest(
            "presence-owner-face-status", service_uid + 1, service_gid,
            host, &service, service_uid);
        REQUIRE(owner_status_wrong_peer.find("peer_credentials_rejected") !=
                std::string::npos);

        const auto owner_bind_unavailable = sovereign::daemon::HandleMissionControlControlRequest(
            "presence-owner-face-bind 00000000000000000000000000000000",
            service_uid, service_gid, host, &service, service_uid);
        REQUIRE(owner_bind_unavailable.find("owner_face_provider_unavailable") !=
                std::string::npos);

        const auto owner_bind_wrong_peer = sovereign::daemon::HandleMissionControlControlRequest(
            "presence-owner-face-bind 00000000000000000000000000000000",
            service_uid + 1, service_gid, host, &service, service_uid);
        REQUIRE(owner_bind_wrong_peer.find("peer_credentials_rejected") !=
                std::string::npos);

        const auto early_activity = sovereign::daemon::HandleMissionControlControlRequest(
            "presence-visual-activity true", service_uid, service_gid,
            host, &service, service_uid);
        REQUIRE(early_activity.find("presence_greeting_suppressed_owner_presence_unverified") !=
                std::string::npos);

        const auto owner_face_stop = sovereign::daemon::HandleMissionControlControlRequest(
            "presence-owner-face-stop", service_uid, service_gid,
            host, &service, service_uid);
        REQUIRE(owner_face_stop.find(R"("enabled":false)") != std::string::npos);

        const auto disabled_again = sovereign::daemon::HandleMissionControlControlRequest(
            "presence-visual-enable off false", service_uid, service_gid,
            host, &service, service_uid);
        REQUIRE(disabled_again.find(R"("ok":true)") != std::string::npos);
        REQUIRE(disabled_again.find(R"("enabled":false)") != std::string::npos);

        const auto after_disable = sovereign::daemon::HandleMissionControlControlRequest(
            "presence-visual-activity true", service_uid, service_gid,
            host, &service, service_uid);
        REQUIRE(after_disable.find("presence_greeting_disabled") != std::string::npos);

        const auto invalid_state = sovereign::daemon::HandleMissionControlControlRequest(
            "presence-visual-activity maybe", service_uid, service_gid,
            host, &service, service_uid);
        REQUIRE(invalid_state.find("invalid_presence_visual_activity_state") !=
                std::string::npos);
    }

    host.Close();
    REQUIRE(!host.IsOpen());
    std::filesystem::remove_all(root, ec);

    std::cout << "presence_chat_service_smoke_test: PASS "
                 "(runtime opt-in default-off, portal permission and Core capability gates, "
                 "idle suppression, explicit disable; no camera or model access)\n";
    return 0;
}
