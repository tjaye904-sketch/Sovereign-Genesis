#include "free_form.hpp"
#include "memory_engine.hpp"
#include "test_require.hpp"
#include "workspace_service.hpp"

#include <filesystem>

int main()
{
    using namespace sovereign::cognitive;
    using namespace sovereign::memory;

    const auto dir = std::filesystem::path("free_form_harvest_smoke_test_data");
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);

    MemoryEngine memory;
    REQUIRE(memory.Open(dir) == MemoryError::Ok);

    FreeFormEngine free_form;
    const auto exit_session = free_form.Activate("owner-a", "workspace-a");
    REQUIRE(exit_session.state == FreeFormState::Active);
    REQUIRE(free_form.IsActive(exit_session.id));
    REQUIRE(free_form.Exit(exit_session.id));
    REQUIRE(!free_form.IsActive(exit_session.id));
    REQUIRE(free_form.Status(exit_session.id)->state == FreeFormState::Closed);

    const auto session = free_form.Activate("owner-a", "workspace-a");
    REQUIRE(session.state == FreeFormState::Active);

    REQUIRE(free_form.Harvest(memory, session.id, "not yet marked").error ==
            MemoryError::InvalidArgument);
    auto records = memory.ListAll();
    REQUIRE(records.Ok());
    REQUIRE(records.value.empty());

    REQUIRE(free_form.Harvest(session.id).has_value());
    REQUIRE(free_form.Harvest(memory, session.id, "   ").error ==
            MemoryError::InvalidArgument);
    records = memory.ListAll();
    REQUIRE(records.Ok());
    REQUIRE(records.value.empty());

    REQUIRE(free_form.Harvest(memory, session.id, "Keep this explicit note").Ok());
    records = memory.ListAll();
    REQUIRE(records.Ok());
    REQUIRE(records.value.size() == 1);
    const auto& record = records.value.front();
    REQUIRE(record.body == "Keep this explicit note");
    REQUIRE(record.metadata.owner == "owner-a");
    REQUIRE(record.metadata.workspace == "workspace-a");
    REQUIRE(record.metadata.retention_class == RetentionClass::FreeFormHarvest);
    REQUIRE(record.metadata.consent_state == MemoryConsentState::Granted);
    REQUIRE(record.metadata.provenance == "free-form-explicit-harvest");
    REQUIRE(free_form.Status(session.id)->state == FreeFormState::Closed);
    REQUIRE(free_form.Harvest(memory, session.id, "duplicate").error ==
            MemoryError::InvalidArgument);

    sovereign::workspace::WorkspaceService workspaces;
    REQUIRE(workspaces.Open(dir / "workspace") ==
            sovereign::workspace::WorkspaceError::Ok);
    auto created = workspaces.Create("creative", "development");
    REQUIRE(created.Ok());
    const auto workspace_id = created.value;
    auto activated = workspaces.SetInteractionMode(
        workspace_id, sovereign::workspace::WorkspaceInteractionMode::FreeForm);
    REQUIRE(activated.Ok());
    REQUIRE(activated.value.previous_mode ==
            sovereign::workspace::WorkspaceInteractionMode::Normal);
    REQUIRE(activated.value.current_mode ==
            sovereign::workspace::WorkspaceInteractionMode::FreeForm);

    auto reset = workspaces.SetInteractionMode(
        workspace_id, sovereign::workspace::WorkspaceInteractionMode::Normal);
    REQUIRE(reset.Ok());
    REQUIRE(reset.value.previous_mode ==
            sovereign::workspace::WorkspaceInteractionMode::FreeForm);
    REQUIRE(reset.value.current_mode ==
            sovereign::workspace::WorkspaceInteractionMode::Normal);
    workspaces.Close();

    REQUIRE(workspaces.Open(dir / "workspace") ==
            sovereign::workspace::WorkspaceError::Ok);
    REQUIRE(workspaces.Get(workspace_id).value.interaction_mode ==
            sovereign::workspace::WorkspaceInteractionMode::Normal);
    workspaces.Close();

    memory.Close();
    std::filesystem::remove_all(dir, ec);
    return 0;
}
