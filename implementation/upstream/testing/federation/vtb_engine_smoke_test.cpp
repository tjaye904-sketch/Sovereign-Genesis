#include "audit_log.hpp"
#include "node_registry.hpp"
#include "vtb.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#define REQUIRE(c) do { if (!(c)) { std::cerr << "REQUIRE failed: " #c " (line " << __LINE__ << ")\n"; return 1; } } while (0)

using sovereign::federation::VtbEngine;
using sovereign::federation::VtbError;
using sovereign::federation::VtbState;
using sovereign::federation::VtbTier;

int main()
{
    namespace fs = std::filesystem;
    const auto root = fs::current_path() / "vtb-engine-smoke-test-data";
    fs::remove_all(root);

    sovereign::node::NodeRegistry nodes;
    REQUIRE(nodes.Open(root) == sovereign::node::NodeError::Ok);
    auto peer = nodes.RegisterPeer("vtb-peer", "local-only");
    REQUIRE(peer.Ok());
    const auto node_id = sovereign::node::NodeRegistry::IdHex(peer.value);

    VtbEngine engine;
    REQUIRE(!engine.RequestEnrollment("before-open").Ok());
    REQUIRE(engine.Open(root));
    auto requested = engine.RequestEnrollment(node_id, {"compute", "build"});
    REQUIRE(requested.Ok());
    REQUIRE(requested.value.state == VtbState::PendingOwner);
    REQUIRE(!requested.value.owner_approved);
    REQUIRE(requested.value.tier == VtbTier::OwnerGate);
    REQUIRE(!requested.value.network_authority);
    REQUIRE(requested.value.egress.empty());
    REQUIRE(!engine.PeerAuthentication()->IsEnrolled(node_id));
    REQUIRE(engine.SetShadow(node_id).error == VtbError::InvalidState);
    REQUIRE(engine.Quarantine(node_id).error == VtbError::InvalidState);
    REQUIRE(engine.List().front().state == VtbState::PendingOwner);
    REQUIRE(engine.RequestEnrollment("other", {}, {"internet"}).error ==
            VtbError::NetworkEgressNotAllowed);
    auto pending = engine.RequestEnrollment("pending-node", {"report"});
    REQUIRE(pending.Ok());
    REQUIRE(pending.value.state == VtbState::PendingOwner);
    REQUIRE(!pending.value.owner_approved);

    auto approved = engine.ApproveOwner(node_id);
    REQUIRE(approved.Ok());
    REQUIRE(approved.value.state == VtbState::Enrolled);
    REQUIRE(approved.value.owner_approved);
    auto quarantined = engine.Quarantine(node_id);
    REQUIRE(quarantined.Ok());
    REQUIRE(quarantined.value.state == VtbState::Quarantined);
    REQUIRE(quarantined.value.owner_approved);
    auto shadow = engine.SetShadow(node_id);
    REQUIRE(shadow.Ok());
    REQUIRE(shadow.value.state == VtbState::Shadow);
    REQUIRE(shadow.value.owner_approved);

    auto* auth = engine.PeerAuthentication();
    REQUIRE(auth != nullptr);
    auto credential = auth->Enroll(node_id, nodes);
    REQUIRE(credential.Ok());
    REQUIRE(engine.List().front().state == VtbState::Shadow);

    const auto vtb_file = root / "federation" / "vtb.dat";
    {
        std::ifstream input(vtb_file);
        const std::string contents((std::istreambuf_iterator<char>(input)),
                                   std::istreambuf_iterator<char>());
        REQUIRE(contents.find(credential.value) == std::string::npos);
        REQUIRE(contents.find("internet") == std::string::npos);
    }

    engine.Close();
    REQUIRE(engine.Open(root));
    REQUIRE(engine.List().size() == 2);
    const auto restored = engine.List();
    REQUIRE(restored[0].node_id == node_id);
    REQUIRE(restored[0].state == VtbState::Shadow);
    REQUIRE(restored[0].owner_approved);
    REQUIRE(restored[0].tools == std::vector<std::string>({"compute", "build"}));
    REQUIRE(restored[0].egress.empty());
    REQUIRE(!restored[0].network_authority);
    REQUIRE(restored[1].node_id == "pending-node");
    REQUIRE(restored[1].state == VtbState::PendingOwner);
    REQUIRE(!restored[1].owner_approved);
    REQUIRE(restored[1].tools == std::vector<std::string>({"report"}));
    REQUIRE(engine.PeerAuthentication()->IsEnrolled(node_id));

    auto revoked = engine.Revoke(node_id);
    REQUIRE(revoked.Ok());
    REQUIRE(revoked.value.state == VtbState::Revoked);
    REQUIRE(!engine.PeerAuthentication()->IsEnrolled(node_id));
    REQUIRE(engine.ApproveOwner(node_id).error == VtbError::InvalidState);
    engine.Close();

    REQUIRE(engine.Open(root));
    REQUIRE(engine.List().size() == 2);
    const auto after_revoke = engine.List();
    REQUIRE(after_revoke[0].node_id == node_id);
    REQUIRE(after_revoke[0].state == VtbState::Revoked);
    REQUIRE(!after_revoke[0].owner_approved);
    REQUIRE(engine.ApproveOwner(node_id).error == VtbError::InvalidState);
    REQUIRE(engine.SetShadow(node_id).error == VtbError::InvalidState);
    REQUIRE(engine.Quarantine(node_id).error == VtbError::InvalidState);
    REQUIRE(!engine.PeerAuthentication()->IsEnrolled(node_id));
    engine.Close();

    sovereign::audit::AuditLog audit;
    REQUIRE(audit.Open(root / "audit") == sovereign::audit::AuditError::Ok);
    auto events = audit.ListByCategory("identity", 10);
    REQUIRE(events.Ok());
    REQUIRE(events.value.size() >= 5);
    for (const auto& event : events.value)
    {
        REQUIRE(event.detail.find("compute") == std::string::npos);
        REQUIRE(event.detail.find("build") == std::string::npos);
        REQUIRE(event.detail.find("report") == std::string::npos);
        REQUIRE(event.detail.find("internet") == std::string::npos);
        REQUIRE(event.detail.find(credential.value) == std::string::npos);
    }
    audit.Close();

    nodes.Close();
    fs::remove_all(root);
    std::cout << "vtb_engine_smoke_test: OK\n";
    return 0;
}
