#include "workspace_service.hpp"
#include "test_require.hpp"
#include <filesystem>
#include <iostream>

using namespace sovereign::workspace;

namespace
{
int FailRandomBytes(unsigned char*, int) { return 0; }
}

int main()
{
    const auto dir =
        std::filesystem::temp_directory_path() / "sov_ws_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    WorkspaceId id{};
    {
        WorkspaceService failed_ws(&FailRandomBytes);
        REQUIRE(failed_ws.Open(dir / "entropy-failure") == WorkspaceError::Ok);
        auto failed_create = failed_ws.Create("must-not-persist", "development");
        REQUIRE(failed_create.error == WorkspaceError::EntropyUnavailable);
        REQUIRE(failed_ws.List().Ok() && failed_ws.List().value.empty());
        failed_ws.Close();
    }
    {
        WorkspaceService ws;
        REQUIRE(ws.Open(dir) == WorkspaceError::Ok);
        auto c = ws.Create("dev", "development");
        REQUIRE(c.Ok());
        id = c.value;
        REQUIRE(ws.List().value.size() == 1);
        REQUIRE(ws.Get(id).value.interaction_mode == WorkspaceInteractionMode::Normal);

        auto changed = ws.SetInteractionMode(id, WorkspaceInteractionMode::FreeForm);
        REQUIRE(changed.Ok());
        REQUIRE(changed.value.previous_mode == WorkspaceInteractionMode::Normal);
        REQUIRE(changed.value.current_mode == WorkspaceInteractionMode::FreeForm);

        auto reset = ws.SetInteractionMode(id, WorkspaceInteractionMode::Normal);
        REQUIRE(reset.Ok());
        REQUIRE(reset.value.previous_mode == WorkspaceInteractionMode::FreeForm);
        REQUIRE(reset.value.current_mode == WorkspaceInteractionMode::Normal);

        REQUIRE(ws.SetInteractionMode(id, WorkspaceInteractionMode::FreeForm).Ok());
        REQUIRE(ws.Archive(id).Ok());
        REQUIRE(ws.Get(id).value.status == WorkspaceStatus::Archived);
        REQUIRE(ws.SetInteractionMode(id, WorkspaceInteractionMode::Normal).error ==
            WorkspaceError::InvalidArgument);
        ws.Close();
    }
    {
        WorkspaceService ws;
        REQUIRE(ws.Open(dir) == WorkspaceError::Ok);
        REQUIRE(ws.Get(id).value.name == "dev");
        REQUIRE(ws.Get(id).value.interaction_mode == WorkspaceInteractionMode::FreeForm);
        ws.Close();
    }
    std::filesystem::remove_all(dir, ec);
    std::cout << "workspace_service_smoke_test: OK\n";
    return 0;
}
