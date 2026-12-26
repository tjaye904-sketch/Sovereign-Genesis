#include "personal_context.hpp"
#include "test_require.hpp"

#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

namespace
{
using sovereign::cognitive::PersonalContextCategory;
using sovereign::cognitive::PersonalContextEntry;
using sovereign::cognitive::PersonalContextStore;

template <typename T>
concept HasIntentField = requires(T value) {
    value.intent;
};

template <typename T>
concept HasInferredSourceField = requires(T value) {
    value.inferred_source;
};

template <typename T>
concept HasSetInferred = requires(T& store, PersonalContextCategory category) {
    store.SetInferred(category, "key", "value", "owner");
};

template <typename T>
concept HasSourceOverride = requires(T& store, PersonalContextCategory category) {
    store.SetManual(category, "key", "value", "owner", "source");
};

static_assert(!HasIntentField<PersonalContextEntry>);
static_assert(!HasInferredSourceField<PersonalContextEntry>);
static_assert(!HasSetInferred<PersonalContextStore>);
static_assert(!HasSourceOverride<PersonalContextStore>);
} // namespace

int main()
{
    using namespace sovereign::cognitive;

    const auto state_directory =
        std::filesystem::current_path() / "personal_context_smoke";
    std::filesystem::remove_all(state_directory);

    constexpr std::array categories{
        PersonalContextCategory::Preferences,
        PersonalContextCategory::Routines,
        PersonalContextCategory::Goals,
        PersonalContextCategory::Projects,
        PersonalContextCategory::Health};

    std::string beta_id;
    {
        PersonalContextStore store;
        REQUIRE(store.Open(state_directory) == PersonalContextError::Ok);

        for (std::size_t index = 0; index < categories.size(); ++index)
        {
            const auto entry = store.SetManual(
                categories[index], "item-" + std::to_string(index),
                "value-" + std::to_string(index), "owner-alpha");
            REQUIRE(entry.Ok());
            REQUIRE(entry.value.category == categories[index]);
            REQUIRE(entry.value.source == "manual_self_report");
        }

        const auto beta = store.SetManual(
            PersonalContextCategory::Preferences, "beta-item", "private",
            "owner-beta");
        REQUIRE(beta.Ok());
        REQUIRE(beta.value.source == "manual_self_report");
        beta_id = beta.value.id;

        REQUIRE(store.SetManual(
                    static_cast<PersonalContextCategory>(5), "invalid", "value",
                    "owner-alpha")
                    .error == PersonalContextError::InvalidArgument);

        const auto alpha_entries = store.List("owner-alpha");
        const auto beta_entries = store.List("owner-beta");
        REQUIRE(alpha_entries.Ok());
        REQUIRE(alpha_entries.value.size() == categories.size());
        REQUIRE(beta_entries.Ok());
        REQUIRE(beta_entries.value.size() == 1);
        REQUIRE(beta_entries.value.front().id == beta_id);

        const auto alpha_export = store.ExportOwner("owner-alpha");
        const auto beta_export = store.ExportOwner("owner-beta");
        REQUIRE(alpha_export.Ok());
        REQUIRE(alpha_export.value.size() == categories.size());
        REQUIRE(beta_export.Ok());
        REQUIRE(beta_export.value.size() == 1);
        REQUIRE(store.Get(beta_id, "owner-alpha").error == PersonalContextError::NotFound);
        REQUIRE(store.DeleteEntry("owner-beta", alpha_entries.value.front().id).error ==
                PersonalContextError::NotFound);

        const auto deleted_id = alpha_entries.value.front().id;
        REQUIRE(store.DeleteEntry("owner-alpha", deleted_id).Ok());
        REQUIRE(store.Get(deleted_id, "owner-alpha").error == PersonalContextError::NotFound);
        REQUIRE(store.List("owner-alpha").value.size() == categories.size() - 1);

        const auto purged = store.PurgeOwner("owner-alpha");
        REQUIRE(purged.Ok());
        REQUIRE(purged.value == categories.size());
        REQUIRE(store.List("owner-alpha").value.empty());
        REQUIRE(store.List("owner-beta").value.size() == 1);
        REQUIRE(store.Save() == PersonalContextError::Ok);
    }

    {
        PersonalContextStore reopened;
        REQUIRE(reopened.Open(state_directory) == PersonalContextError::Ok);
        REQUIRE(reopened.List("owner-alpha").value.empty());
        REQUIRE(reopened.List("owner-beta").value.size() == 1);
    }

    const auto data_file = state_directory / "personal_context.dat";
    std::ifstream input(data_file, std::ios::binary);
    REQUIRE(input.good());
    std::string contents{
        std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    input.close();
    const std::string manual_source_hex = "6d616e75616c5f73656c665f7265706f7274";
    const auto source_position = contents.find(manual_source_hex);
    REQUIRE(source_position != std::string::npos);
    contents.replace(source_position, manual_source_hex.size(), "696e666572726564");
    {
        std::ofstream output(data_file, std::ios::binary | std::ios::trunc);
        REQUIRE(output.good());
        output << contents;
        REQUIRE(output.good());
    }
    PersonalContextStore rejects_inferred_source;
    REQUIRE(rejects_inferred_source.Open(state_directory) ==
            PersonalContextError::StorageFailure);

    std::filesystem::remove_all(state_directory);
    std::cout << "personal_context_smoke_test: OK\n";
    return 0;
}
