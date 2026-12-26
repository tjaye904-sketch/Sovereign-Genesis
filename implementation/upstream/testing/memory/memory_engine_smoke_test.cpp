#include "memory_engine.hpp"
#include "test_require.hpp"
#include <filesystem>
#include <iostream>

using namespace sovereign::memory;

int main()
{
    const auto dir = std::filesystem::path("memory_engine_smoke_test_data");
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);

    RecordId id{};
    {
        MemoryEngine mem;
        REQUIRE(mem.Open(dir) == MemoryError::Ok);
        MemoryRecord r;
        r.tags = {"project", "sovereign"};
        r.metadata.workspace = "development";
        r.body = "Identity validated with Argon2 debt";
        auto app = mem.Append(r);
        REQUIRE(app.Ok());
        id = app.value;
        auto got = mem.Get(id);
        REQUIRE(got.Ok());
        REQUIRE(got.value.body.find("Identity") != std::string::npos);
        auto development_hits = mem.Search("Argon2", "development");
        REQUIRE(development_hits.Ok() && development_hits.value.size() == 1);
        auto health_hits = mem.Search("Argon2", "health");
        REQUIRE(health_hits.Ok() && health_hits.value.empty());
        REQUIRE(mem.Search("Argon2", "").error == MemoryError::InvalidArgument);
        auto by = mem.ListByTag("sovereign");
        REQUIRE(by.Ok());
        REQUIRE(by.value.size() == 1);
        mem.Close();
    }
    {
        MemoryEngine mem;
        REQUIRE(mem.Open(dir) == MemoryError::Ok);
        auto got = mem.Get(id);
        REQUIRE(got.Ok());
        REQUIRE(got.value.tags.size() >= 1);
        auto scoped_after_restart = mem.Search("Argon2", "development");
        REQUIRE(scoped_after_restart.Ok() && scoped_after_restart.value.size() == 1);
        mem.Close();
    }

    {
        MemoryEngine mem;
        REQUIRE(mem.Open(dir) == MemoryError::Ok);

        const auto make_record = [](const std::string& body,
                                    RetentionClass retention,
                                    MemoryConsentState consent =
                                        MemoryConsentState::NotGranted,
                                    const std::string& owner = {},
                                    const std::string& workspace = {},
                                    const std::string& consent_basis = {}) {
            MemoryRecord record;
            record.body = body;
            record.metadata.retention_class = retention;
            record.metadata.consent_state = consent;
            record.metadata.owner = owner;
            record.metadata.workspace = workspace;
            record.metadata.consent_basis = consent_basis;
            return record;
        };

        auto free_form = make_record(
            "free form without consent", RetentionClass::FreeFormHarvest);
        REQUIRE(mem.Append(free_form).error == MemoryError::ConsentRequired);
        auto adversarial = make_record(
            "adversarial without consent", RetentionClass::AdversarialSealed);
        REQUIRE(mem.Append(adversarial).error == MemoryError::ConsentRequired);

        free_form.metadata.consent_state = MemoryConsentState::Granted;
        auto free_form_app = mem.Append(free_form);
        REQUIRE(free_form_app.Ok());
        adversarial.metadata.consent_state = MemoryConsentState::Granted;
        auto adversarial_app = mem.Append(adversarial);
        REQUIRE(adversarial_app.Ok());

        auto delete_record =
            mem.Append(make_record("delete target", RetentionClass::Durable));
        REQUIRE(delete_record.Ok());
        REQUIRE(mem.Delete(delete_record.value).Ok());
        auto pending = mem.Get(delete_record.value);
        REQUIRE(pending.Ok());
        REQUIRE(pending.value.metadata.deletion_state ==
                MemoryDeletionState::DeletePending);
        auto listed = mem.ListAll();
        REQUIRE(listed.Ok());
        bool pending_is_listed = false;
        for (const auto& record : listed.value)
            pending_is_listed |= record.id == delete_record.value &&
                record.metadata.deletion_state == MemoryDeletionState::DeletePending;
        REQUIRE(pending_is_listed);
        auto purged = mem.PurgeDeleted();
        REQUIRE(purged.Ok());
        REQUIRE(purged.value == 1);
        REQUIRE(mem.Get(delete_record.value).error == MemoryError::NotFound);
        listed = mem.ListAll();
        REQUIRE(listed.Ok());
        bool deleted_is_listed = false;
        for (const auto& record : listed.value)
            deleted_is_listed |= record.id == delete_record.value;
        REQUIRE(!deleted_is_listed);

        auto owner_record =
            mem.Append(make_record("owner target", RetentionClass::Durable,
                                   MemoryConsentState::NotGranted, "owner-a"));
        REQUIRE(owner_record.Ok());
        auto owner_deleted = mem.DeleteByOwner("owner-a");
        REQUIRE(owner_deleted.Ok());
        REQUIRE(owner_deleted.value == 1);
        pending = mem.Get(owner_record.value);
        REQUIRE(pending.Ok());
        REQUIRE(pending.value.metadata.deletion_state ==
                MemoryDeletionState::DeletePending);
        purged = mem.PurgeDeleted();
        REQUIRE(purged.Ok());
        REQUIRE(purged.value == 1);
        REQUIRE(mem.Get(owner_record.value).error == MemoryError::NotFound);

        auto workspace_record =
            mem.Append(make_record("workspace target", RetentionClass::Durable,
                                   MemoryConsentState::NotGranted, {},
                                   "workspace-a"));
        REQUIRE(workspace_record.Ok());
        auto workspace_deleted = mem.DeleteByWorkspace("workspace-a");
        REQUIRE(workspace_deleted.Ok());
        REQUIRE(workspace_deleted.value == 1);
        pending = mem.Get(workspace_record.value);
        REQUIRE(pending.Ok());
        REQUIRE(pending.value.metadata.deletion_state ==
                MemoryDeletionState::DeletePending);
        purged = mem.PurgeDeleted();
        REQUIRE(purged.Ok());
        REQUIRE(purged.value == 1);
        REQUIRE(mem.Get(workspace_record.value).error == MemoryError::NotFound);

        auto consent_record =
            mem.Append(make_record("consent target", RetentionClass::Durable,
                                   MemoryConsentState::Granted, {}, {},
                                   "consent-a"));
        REQUIRE(consent_record.Ok());
        auto consent_revoked = mem.RevokeConsent("consent-a");
        REQUIRE(consent_revoked.Ok());
        REQUIRE(consent_revoked.value == 1);
        pending = mem.Get(consent_record.value);
        REQUIRE(pending.Ok());
        REQUIRE(pending.value.metadata.consent_state ==
                MemoryConsentState::Revoked);
        REQUIRE(pending.value.metadata.deletion_state ==
                MemoryDeletionState::DeletePending);
        purged = mem.PurgeDeleted();
        REQUIRE(purged.Ok());
        REQUIRE(purged.value == 1);
        REQUIRE(mem.Get(consent_record.value).error == MemoryError::NotFound);

        mem.Close();
    }

    std::filesystem::remove_all(dir, ec);
    std::cout << "memory_engine_smoke_test: OK\n";
    return 0;
}
