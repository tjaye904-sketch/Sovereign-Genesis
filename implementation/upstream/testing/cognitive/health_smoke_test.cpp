#include "health.hpp"
#include "test_require.hpp"

#include <cmath>
#include <filesystem>
#include <string>

// HLT-001–040: signal opt-in, personal baselines, warn-only notices, and purge.
namespace
{
bool Near(double actual, double expected)
{
    return std::abs(actual - expected) < 0.000001;
}
} // namespace

int main()
{
    using namespace sovereign::cognitive;

    const auto directory =
        std::filesystem::current_path() / "health_smoke_test_data";
    std::error_code ec;
    std::filesystem::remove_all(directory, ec);

    HealthEngine health;
    REQUIRE(health.Open(directory) == HealthError::Ok);

    constexpr const char* owner = "owner-alpha";
    constexpr const char* other_owner = "owner-beta";

    REQUIRE(health.OptIn(owner, "heart_rate") == HealthError::Ok);
    REQUIRE(health.OptIn(owner, "sleep") == HealthError::Ok);
    REQUIRE(health.OptIn(owner, "activity") == HealthError::Ok);
    REQUIRE(health.OptIn(owner, "ecg") == HealthError::UnsupportedSignal);
    REQUIRE(health.OptIn(owner, "ECG") == HealthError::UnsupportedSignal);
    REQUIRE(health.AddReading(owner, {"ecg", 72.0, 100}).error ==
            HealthError::UnsupportedSignal);
    REQUIRE(health.AddReading(other_owner, {"heart_rate", 55.0, 100}).error ==
            HealthError::NotOptedIn);
    REQUIRE(health.OptIn(other_owner, "heart_rate") == HealthError::Ok);
    REQUIRE(health.AddReading(other_owner, {"heart_rate", 55.0, 100}).Ok());

    REQUIRE(health.AddReading(owner, {"heart_rate", 60.0, 100}).Ok());
    REQUIRE(health.AddReading(owner, {"heart_rate", 80.0, 110}).Ok());
    REQUIRE(health.AddReading(owner, {"heart_rate", 100.0, 115}).Ok());
    REQUIRE(health.AddReading(owner, {"sleep", 7.0, 115}).Ok());
    REQUIRE(health.AddReading(owner, {"activity", 500.0, 115}).Ok());
    REQUIRE(health.SetRetention(owner, 10) == HealthError::Ok);

    const auto notice = health.WarnOnlyNotice(owner, {"heart_rate", 90.0, 120});
    REQUIRE(notice.Ok());
    REQUIRE(notice.value.warn_only);
    REQUIRE(notice.value.text.find("Personal baseline") != std::string::npos);
    REQUIRE(notice.value.text.find("diagnosis") == std::string::npos);
    REQUIRE(Near(notice.value.baseline_delta, 10.0));

    // Comparing a candidate is informational: it does not add it to the baseline.
    const auto repeated_notice = health.Compare(owner, {"heart_rate", 90.0, 120});
    REQUIRE(repeated_notice.Ok());
    REQUIRE(repeated_notice.value.warn_only);
    REQUIRE(Near(repeated_notice.value.baseline_delta, 10.0));

    const auto own_baseline = health.Compare(other_owner, {"heart_rate", 110.0, 120});
    REQUIRE(own_baseline.Ok());
    REQUIRE(own_baseline.value.warn_only);
    REQUIRE(own_baseline.value.text.find("Personal baseline") != std::string::npos);
    REQUIRE(Near(own_baseline.value.baseline_delta, 55.0));

    const auto expired = health.PurgeExpired(120);
    REQUIRE(expired.Ok());
    REQUIRE(expired.value == 2);
    const auto retained_baseline = health.Compare(owner, {"heart_rate", 110.0, 120});
    REQUIRE(retained_baseline.Ok());
    REQUIRE(Near(retained_baseline.value.baseline_delta, 10.0));
    const auto other_retained = health.Compare(other_owner, {"heart_rate", 110.0, 120});
    REQUIRE(other_retained.Ok());
    REQUIRE(Near(other_retained.value.baseline_delta, 55.0));

    const auto purged = health.PurgeOwner(owner);
    REQUIRE(purged.Ok());
    REQUIRE(purged.value == 7);
    REQUIRE(health.Compare(owner, {"heart_rate", 110.0, 120}).error ==
            HealthError::NotOptedIn);
    REQUIRE(health.OptIn(owner, "heart_rate") == HealthError::Ok);
    const auto empty_baseline = health.Compare(owner, {"heart_rate", 110.0, 120});
    REQUIRE(empty_baseline.Ok());
    REQUIRE(Near(empty_baseline.value.baseline_delta, 0.0));
    REQUIRE(health.Compare(other_owner, {"heart_rate", 110.0, 120}).Ok());
    REQUIRE(health.Save() == HealthError::Ok);

    std::filesystem::remove_all(directory, ec);
    return 0;
}
