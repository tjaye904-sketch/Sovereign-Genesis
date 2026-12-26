#include "capability_registry.hpp"

#include <filesystem>
#include <iostream>

#define REQUIRE(cond) \
    do { if (!(cond)) { std::cerr << "REQUIRE failed: " #cond "\n"; return 1; } } while (0)

int main()
{
    namespace fs = std::filesystem;
    auto root = fs::temp_directory_path() / "sov-cap-reg";
    fs::remove_all(root);

    sovereign::capability::CapabilityRegistry reg;
    REQUIRE(reg.Open(root) == sovereign::capability::CapabilityError::Ok);
    auto n = reg.SeedDefaults();
    REQUIRE(n.Ok());
    REQUIRE(n.value >= 10);

    auto list = reg.List();
    REQUIRE(list.Ok());
    REQUIRE(list.value.size() >= n.value);
    const auto execute = reg.Get("host.execute");
    REQUIRE(execute.Ok() && !execute.value.enabled);
    REQUIRE(execute.value.lock_state ==
            sovereign::capability::CapabilityLockState::Locked);
    const auto provision = reg.Get("host.provision");
    REQUIRE(provision.Ok() && !provision.value.enabled);
    REQUIRE(provision.value.lock_state ==
            sovereign::capability::CapabilityLockState::Locked);
    const auto microphone = reg.Get("host.microphone");
    REQUIRE(microphone.Ok() && !microphone.value.enabled);
    REQUIRE(microphone.value.lock_state ==
            sovereign::capability::CapabilityLockState::Locked);
    const auto camera = reg.Get("host.camera");
    REQUIRE(camera.Ok() && !camera.value.enabled);
    REQUIRE(camera.value.lock_state ==
            sovereign::capability::CapabilityLockState::Locked);
    const auto runtime_inspect = reg.Get("workspace.runtime.inspect");
    REQUIRE(runtime_inspect.Ok() && runtime_inspect.value.enabled);
    REQUIRE(runtime_inspect.value.lock_state ==
            sovereign::capability::CapabilityLockState::Unlocked);
    const auto runtime_manage = reg.Get("workspace.runtime.manage");
    REQUIRE(runtime_manage.Ok() && !runtime_manage.value.enabled);
    REQUIRE(runtime_manage.value.lock_state ==
            sovereign::capability::CapabilityLockState::Locked);
    const auto runtime_execute = reg.Get("workspace.runtime.execute");
    REQUIRE(runtime_execute.Ok() && !runtime_execute.value.enabled);
    REQUIRE(runtime_execute.value.lock_state ==
            sovereign::capability::CapabilityLockState::Locked);
    REQUIRE(reg.SetEnabled("host.execute", true).error ==
            sovereign::capability::CapabilityError::LockViolation);
    REQUIRE(reg.SetLockState("host.execute",
                             sovereign::capability::CapabilityLockState::Unlocked).Ok());
    REQUIRE(reg.SetEnabled("host.execute", true).Ok());
    REQUIRE(reg.SeedDefaults().Ok());
    const auto owner_unlocked = reg.Get("host.execute");
    REQUIRE(owner_unlocked.Ok() && owner_unlocked.value.enabled);
    REQUIRE(owner_unlocked.value.lock_state ==
            sovereign::capability::CapabilityLockState::Unlocked);
    REQUIRE(owner_unlocked.value.source == "owner-approved");

    REQUIRE(reg.SetEnabled("host.computer_use", false).Ok());
    auto en = reg.IsEnabled("host.computer_use");
    REQUIRE(en.Ok() && !en.value);
    REQUIRE(reg.SetEnabled("host.computer_use", true).Ok());

    sovereign::capability::Capability custom;
    custom.id = "ops.custom_probe";
    custom.description = "test";
    custom.enabled = true;
    custom.source = "operator";
    REQUIRE(reg.Register(custom).Ok());
    auto registered = reg.Get("ops.custom_probe");
    REQUIRE(registered.Ok());
    REQUIRE(registered.value.lock_state
            == sovereign::capability::CapabilityLockState::Locked);
    REQUIRE(!registered.value.enabled);
    auto enabled = reg.IsEnabled("ops.custom_probe");
    REQUIRE(enabled.Ok() && !enabled.value);
    REQUIRE(reg.SetEnabled("ops.custom_probe", true).error
            == sovereign::capability::CapabilityError::LockViolation);

    REQUIRE(reg.SetLockState("ops.custom_probe",
                             sovereign::capability::CapabilityLockState::Unlocked).Ok());
    registered = reg.Get("ops.custom_probe");
    REQUIRE(registered.Ok());
    REQUIRE(registered.value.lock_state
            == sovereign::capability::CapabilityLockState::Unlocked);
    REQUIRE(!registered.value.enabled);
    enabled = reg.IsEnabled("ops.custom_probe");
    REQUIRE(enabled.Ok() && !enabled.value);
    REQUIRE(reg.SetEnabled("ops.custom_probe", true).Ok());

    // fail-closed unknown
    auto unk = reg.IsEnabled("totally.unknown");
    REQUIRE(unk.Ok() && !unk.value);

    reg.Close();
    // reopen persistence
    sovereign::capability::CapabilityRegistry reg2;
    REQUIRE(reg2.Open(root) == sovereign::capability::CapabilityError::Ok);
    REQUIRE(reg2.Get("ops.custom_probe").Ok());

    fs::remove_all(root);
    std::cout << "capability_registry_smoke_test: OK\n";
    return 0;
}
