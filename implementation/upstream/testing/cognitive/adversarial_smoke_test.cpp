#include "adversarial.hpp"
#include "test_require.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace
{

void RequireNoBiometricIntegration()
{
    const char* source_root = std::getenv("SOVEREIGN_TEST_SOURCE_ROOT");
    REQUIRE(source_root != nullptr);

    constexpr std::array<const char*, 2> sources{
        "core/cognitive/adversarial.hpp",
        "core/cognitive/adversarial.cpp"};
    constexpr std::array<const char*, 4> forbidden_terms{
        "biometric", "heart_rate", "heart rate", "physiology"};

    for (const auto* relative_path : sources)
    {
        std::ifstream input(std::filesystem::path(source_root) / relative_path);
        REQUIRE(input.good());
        std::string contents{
            std::istreambuf_iterator<char>(input),
            std::istreambuf_iterator<char>()};
        std::transform(contents.begin(), contents.end(), contents.begin(),
                       [](unsigned char ch) {
                           return static_cast<char>(std::tolower(ch));
                       });
        for (const auto* term : forbidden_terms)
            REQUIRE(contents.find(term) == std::string::npos);
    }
}

} // namespace

int main()
{
    using namespace sovereign::cognitive;

    constexpr std::array<AdversarialMode, 4> modes{
        AdversarialMode::Pressure,
        AdversarialMode::RedTeam,
        AdversarialMode::DevilAdvocate,
        AdversarialMode::StressTest};
    constexpr std::uint64_t start_time = 1000;

    for (const auto mode : modes)
    {
        AdversarialEngine engine;
        REQUIRE(engine.ProcessPhrase(
                    "unrelated request", mode, true, start_time) ==
                AdversarialCommandResult::Ignored);
        REQUIRE(engine.ProcessPhrase(
                    "session-a",
                    "  GET THERE  ",
                    mode,
                    false,
                    start_time) == AdversarialCommandResult::ConsentRequired);
        REQUIRE(engine.ProcessPhrase(
                    "session-a",
                    AdversarialEngine::ActivationPhrase,
                    mode,
                    true,
                    start_time) == AdversarialCommandResult::ConsentRequired);
        REQUIRE(engine.State(start_time) == AdversarialState::Inactive);

        REQUIRE(engine.ConfirmOutLoud(
            "session-a", AdversarialEngine::OutLoudConfirmationPhrase));
        REQUIRE(engine.ProcessPhrase(
                    "session-a",
                    "  GET THERE  ",
                    mode,
                    true,
                    start_time) == AdversarialCommandResult::Activated);
        REQUIRE(engine.State(start_time) == AdversarialState::Active);
        REQUIRE(engine.ActiveMode(start_time) == mode);

        const auto cooldown_end = start_time + AdversarialEngine::CooldownSeconds;
        REQUIRE(engine.ProcessPhrase(
                    "session-a",
                    "IM DONE",
                    std::nullopt,
                    false,
                    start_time + 1) == AdversarialCommandResult::Exited);
        REQUIRE(engine.State(start_time + 1) == AdversarialState::Cooldown);
        REQUIRE(!engine.ActiveMode(start_time + 1).has_value());
        REQUIRE(engine.CooldownUntil() == cooldown_end + 1);
        REQUIRE(engine.ProcessPhrase(
                    "session-b",
                    AdversarialEngine::ActivationPhrase,
                    mode,
                    true,
                    cooldown_end) == AdversarialCommandResult::CooldownActive);
        REQUIRE(engine.State(cooldown_end) == AdversarialState::Cooldown);
        REQUIRE(engine.State(cooldown_end + 1) == AdversarialState::Inactive);
        REQUIRE(engine.ProcessPhrase(
                    "session-b",
                    AdversarialEngine::ActivationPhrase,
                    mode,
                    true,
                    cooldown_end + 1) == AdversarialCommandResult::ConsentRequired);
        REQUIRE(engine.ConfirmOutLoud(
            "session-b", AdversarialEngine::OutLoudConfirmationPhrase));
        REQUIRE(engine.ProcessPhrase(
                    "session-b",
                    AdversarialEngine::ActivationPhrase,
                    mode,
                    true,
                    cooldown_end + 1) == AdversarialCommandResult::Activated);
        REQUIRE(engine.ActiveMode(cooldown_end + 1) == mode);
    }

    RequireNoBiometricIntegration();
    return 0;
}
