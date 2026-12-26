#include "native_interaction_audit_sink.hpp"
#include "test_require.hpp"

#include <filesystem>
#include <iostream>

int main()
{
    const auto root = std::filesystem::temp_directory_path()
        / "sovereign_native_interaction_audit_sink_smoke";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    REQUIRE(!ec);
    std::filesystem::create_directories(root, ec);
    REQUIRE(!ec);

    sovereign::audit::AuditLog audit_log;
    REQUIRE(audit_log.Open(root) == sovereign::audit::AuditError::Ok);
    sovereign::product::AuditLogInteractionSink sink(audit_log);

    sovereign::cognitive::InteractionAuditEvent event;
    event.interaction_id.bytes.fill(0xa5);
    event.actor.bytes[0] = 7;
    event.event_type = "execution.completed";
    event.outcome = "verified";
    event.intent_plan_sha256 = std::string(64, 'a');
    event.execution_plan_sha256 = std::string(64, 'b');
    event.decision_ref = "decision-ref-1";
    event.detail = "verified_steps=2;route=branch,ref=4\\tail\nline\rreturn";
    event.evidence_refs = {"evidence://step/1;ref,one=two", "evidence://step/2"};
    event.occurred_unix_seconds = 1234;

    REQUIRE(sink.Append(event));
    const auto chain = audit_log.VerifyChain();
    REQUIRE(chain.Ok());
    REQUIRE(chain.value);

    const auto entries = audit_log.List(10);
    REQUIRE(entries.Ok());
    REQUIRE(entries.value.size() == 1);
    REQUIRE(entries.value[0].category == "executor");
    REQUIRE(entries.value[0].action == "execution.completed");
    REQUIRE(entries.value[0].subject.size() == 32);
    REQUIRE(entries.value[0].detail.find("intent_plan_sha256=" + std::string(64, 'a'))
        != std::string::npos);
    REQUIRE(entries.value[0].detail.find("evidence://step/2") != std::string::npos);
    REQUIRE(entries.value[0].detail.find(
        "detail=verified_steps%3D2%3Broute%3Dbranch%2Cref%3D4%5Ctail%0Aline%0Dreturn")
        != std::string::npos);
    REQUIRE(entries.value[0].detail.find(
        "evidence_ref_0=evidence://step/1%3Bref%2Cone%3Dtwo") != std::string::npos);
    REQUIRE(entries.value[0].detail.find("evidence_ref_1=evidence://step/2") != std::string::npos);
    REQUIRE(entries.value[0].detail.find("private objective") == std::string::npos);

    audit_log.Close();
    std::filesystem::remove_all(root, ec);
    REQUIRE(!ec);
    std::cout << "native interaction audit adapter preserves the append-only audit chain\n";
    return 0;
}
