#include "semantic_store.hpp"
#include "local_embedder.hpp"

#include <cstdlib>
#include <string>

#include <filesystem>
#include <iostream>

#define REQUIRE(condition) do { if (!(condition)) { std::cerr << "REQUIRE failed: " #condition "\n"; return 1; } } while (0)

int main()
{
    // No embedding model is selected implicitly. An unset Owner-selected model
    // must use the deterministic offline hash-v1 implementation.
    const char* prior_model_env = std::getenv("SOVEREIGN_EMBED_MODEL");
    const bool had_model_env = prior_model_env != nullptr;
    const std::string prior_model = had_model_env ? prior_model_env : "";
#ifdef _WIN32
    REQUIRE(_putenv_s("SOVEREIGN_EMBED_MODEL", "") == 0);
#else
    REQUIRE(unsetenv("SOVEREIGN_EMBED_MODEL") == 0);
#endif
    const std::string fallback_text = "Owner-selected embedding model is not configured";
    std::string model_used;
    const auto fallback_embedding = sovereign::semantic::EmbedText(fallback_text, &model_used);
    const auto expected_embedding = sovereign::semantic::EmbedTextHash(fallback_text);
    REQUIRE(model_used == "hash-v1");
    REQUIRE(fallback_embedding.v == expected_embedding.v);
#ifdef _WIN32
    REQUIRE(_putenv_s("SOVEREIGN_EMBED_MODEL", had_model_env ? prior_model.c_str() : "") == 0);
#else
    if (had_model_env)
        REQUIRE(setenv("SOVEREIGN_EMBED_MODEL", prior_model.c_str(), 1) == 0);
    else
        REQUIRE(unsetenv("SOVEREIGN_EMBED_MODEL") == 0);
#endif
    const auto root = std::filesystem::temp_directory_path() / "sov-semantic-scope";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);

    {
        sovereign::semantic::SemanticStore store;
        REQUIRE(store.Open(root) == sovereign::semantic::SemanticError::Ok);
        REQUIRE(store.Upsert("private development note", {"test"}, "development").Ok());
        REQUIRE(store.Upsert("private health note", {"test"}, "health").Ok());
        REQUIRE(store.Upsert("unscoped legacy note", {"test"}, "").error ==
                sovereign::semantic::SemanticError::InvalidArgument);

        const auto development = store.Query("private", "development", 10);
        REQUIRE(development.Ok());
        REQUIRE(development.value.size() == 1);
        REQUIRE(development.value.front().record.workspace == "development");

        const auto health = store.Query("private", "health", 10);
        REQUIRE(health.Ok());
        REQUIRE(health.value.size() == 1);
        REQUIRE(health.value.front().record.workspace == "health");

        REQUIRE(store.Query("private", "", 10).error ==
                sovereign::semantic::SemanticError::InvalidArgument);
        store.Close();
    }

    {
        sovereign::semantic::SemanticStore store;
        REQUIRE(store.Open(root) == sovereign::semantic::SemanticError::Ok);
        const auto development = store.Query("private", "development", 10);
        REQUIRE(development.Ok() && development.value.size() == 1);
        const auto health = store.Query("private", "health", 10);
        REQUIRE(health.Ok() && health.value.size() == 1);
        store.Close();
    }

    std::filesystem::remove_all(root, ec);
    std::cout << "semantic_store_scope_smoke_test: OK\n";
    return 0;
}
