#include "adversarial.hpp"
#include "memory_engine.hpp"
#include "test_require.hpp"

#include <filesystem>

int main()
{
    using namespace sovereign::cognitive;
    using namespace sovereign::memory;

    AdversarialEngine engine;
    REQUIRE(!engine.ConfirmOutLoud("", AdversarialEngine::OutLoudConfirmationPhrase));
    REQUIRE(!engine.ConfirmOutLoud("session-a", "Say it out loud"));
    REQUIRE(!engine.ConfirmOutLoud("session-a", " say it out loud"));
    REQUIRE(engine.ProcessPhrase(
                "session-a",
                AdversarialEngine::ActivationPhrase,
                AdversarialMode::RedTeam,
                true,
                1000) == AdversarialCommandResult::ConsentRequired);
    REQUIRE(engine.ProcessPhrase(
                AdversarialEngine::ActivationPhrase,
                AdversarialMode::RedTeam,
                true,
                1000) == AdversarialCommandResult::ConsentRequired);

    REQUIRE(engine.ConfirmOutLoud(
        "session-a", AdversarialEngine::OutLoudConfirmationPhrase));
    REQUIRE(engine.ProcessPhrase(
                "session-b",
                AdversarialEngine::ActivationPhrase,
                AdversarialMode::RedTeam,
                true,
                1000) == AdversarialCommandResult::ConsentRequired);
    REQUIRE(engine.ProcessPhrase(
                "session-a",
                AdversarialEngine::ActivationPhrase,
                AdversarialMode::RedTeam,
                false,
                1000) == AdversarialCommandResult::ConsentRequired);
    REQUIRE(engine.ProcessPhrase(
                "session-a",
                AdversarialEngine::ActivationPhrase,
                AdversarialMode::RedTeam,
                true,
                1000) == AdversarialCommandResult::Activated);

    const auto directory =
        std::filesystem::path("adversarial_confirmation_smoke_test_data");
    std::error_code ec;
    std::filesystem::remove_all(directory, ec);

    MemoryEngine memory;
    REQUIRE(memory.Open(directory) == MemoryError::Ok);
    REQUIRE(engine.AppendSealed(memory, "session-a", "sealed note").error ==
            MemoryError::ConsentRequired);
    auto records = memory.ListAll();
    REQUIRE(records.Ok());
    REQUIRE(records.value.empty());

    REQUIRE(engine.ConfirmOutLoud(
        "session-a", AdversarialEngine::OutLoudConfirmationPhrase));
    REQUIRE(engine.AppendSealed(memory, "session-a", "  ").error ==
            MemoryError::InvalidArgument);
    REQUIRE(engine.AppendSealed(
                memory,
                "session-a",
                "sealed adversarial note",
                "owner-a",
                "workspace-a")
                .Ok());
    records = memory.ListAll();
    REQUIRE(records.Ok());
    REQUIRE(records.value.size() == 1);
    const auto& record = records.value.front();
    REQUIRE(record.body == "sealed adversarial note");
    REQUIRE(record.metadata.owner == "owner-a");
    REQUIRE(record.metadata.workspace == "workspace-a");
    REQUIRE(record.metadata.retention_class == RetentionClass::AdversarialSealed);
    REQUIRE(record.metadata.consent_state == MemoryConsentState::Granted);
    REQUIRE(record.metadata.consent_basis == "adversarial-session:session-a");
    REQUIRE(record.metadata.provenance == "adversarial-out-loud-release");
    REQUIRE(engine.AppendSealed(memory, "session-a", "second note").error ==
            MemoryError::ConsentRequired);

    memory.Close();
    std::filesystem::remove_all(directory, ec);
    return 0;
}
