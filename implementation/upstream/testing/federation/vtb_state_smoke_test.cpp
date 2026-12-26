#include "vtb.hpp"

#include <iostream>
#include <string>
#include <vector>

#define REQUIRE(c) do { if (!(c)) { std::cerr << "REQUIRE failed: " #c " (line " << __LINE__ << ")\n"; return 1; } } while (0)

using sovereign::federation::OwnerGate;
using sovereign::federation::VtbError;
using sovereign::federation::VtbState;
using sovereign::federation::VtbTier;

int main()
{
    sovereign::federation::VtbEnrollment defaults;
    REQUIRE(defaults.state == VtbState::PendingOwner);
    REQUIRE(!defaults.owner_approved);
    REQUIRE(defaults.tier == VtbTier::OwnerGate);
    REQUIRE(!defaults.network_authority);
    REQUIRE(defaults.node_compute);
    REQUIRE(defaults.tools.empty());
    REQUIRE(defaults.egress.empty());

    OwnerGate gate;

    auto pending = gate.Enroll("node-1", {"compute", "build"}, {}, 1234);
    REQUIRE(pending.Ok());
    REQUIRE(pending.value.state == VtbState::PendingOwner);
    REQUIRE(!pending.value.owner_approved);
    REQUIRE(pending.value.tier == VtbTier::OwnerGate);
    REQUIRE(!pending.value.network_authority);
    REQUIRE(pending.value.node_compute);
    REQUIRE(pending.value.egress.empty());
    REQUIRE(pending.value.created_at == 1234);
    REQUIRE(pending.value.tools == std::vector<std::string>({"compute", "build"}));

    REQUIRE(gate.Enroll("node-1").error == VtbError::AlreadyExists);
    REQUIRE(gate.Enroll("node-2", {}, {"internet"}).error ==
            VtbError::NetworkEgressNotAllowed);
    REQUIRE(gate.Approve("missing").error == VtbError::NotFound);
    REQUIRE(gate.Quarantine("node-1").error == VtbError::InvalidState);
    REQUIRE(gate.SetShadow("node-1").error == VtbError::InvalidState);
    REQUIRE(gate.Get("node-1").value.state == VtbState::PendingOwner);
    REQUIRE(!gate.Get("node-1").value.owner_approved);

    auto approved = gate.Approve("node-1");
    REQUIRE(approved.Ok());
    REQUIRE(approved.value.state == VtbState::Enrolled);
    REQUIRE(approved.value.owner_approved);

    auto shadow = gate.SetShadow("node-1");
    REQUIRE(shadow.Ok());
    REQUIRE(shadow.value.state == VtbState::Shadow);
    REQUIRE(shadow.value.owner_approved);

    auto quarantined = gate.Quarantine("node-1");
    REQUIRE(quarantined.Ok());
    REQUIRE(quarantined.value.state == VtbState::Quarantined);
    REQUIRE(quarantined.value.owner_approved);
    REQUIRE(gate.Approve("node-1").value.state == VtbState::Enrolled);

    auto revoked = gate.Revoke("node-1");
    REQUIRE(revoked.Ok());
    REQUIRE(revoked.value.state == VtbState::Revoked);
    REQUIRE(!revoked.value.owner_approved);
    REQUIRE(gate.Approve("node-1").error == VtbError::InvalidState);
    REQUIRE(gate.Quarantine("node-1").error == VtbError::InvalidState);
    REQUIRE(gate.SetShadow("node-1").error == VtbError::InvalidState);
    REQUIRE(gate.List().size() == 1);
    REQUIRE(gate.Get("node-1").value.state == VtbState::Revoked);

    std::cout << "vtb_state_smoke_test: OK\n";
    return 0;
}
