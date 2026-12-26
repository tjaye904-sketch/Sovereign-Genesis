#include "sync_service.hpp"
#include "test_require.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>

#ifndef _WIN32
#include <sys/stat.h>
#endif

using namespace sovereign::sync;

namespace
{
int FailRandomBytes(unsigned char*, int) { return 0; }
}

int main()
{
    const auto root = std::filesystem::temp_directory_path() / "sov_sync_test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);

    PrincipalId actor{};
    actor.bytes[0] = 5;

    {
        SyncService failed_sync(&FailRandomBytes);
        REQUIRE(failed_sync.Open(root / "entropy-failure") == SyncError::Ok);
        auto failed_record = failed_sync.RecordExport(actor, "folder", "/tmp/bundle");
        REQUIRE(failed_record.error == SyncError::EntropyUnavailable);
        REQUIRE(failed_sync.List().Ok() && failed_sync.List().value.empty());
        failed_sync.Close();
        REQUIRE(failed_sync.List().error == SyncError::StorageFailure);
    }

    const std::string channel = "usb|with\\escape\nline";
    const std::string payload = "/tmp/bundle|part\nline";
    {
        SyncService sync;
        REQUIRE(sync.Open(root / "valid") == SyncError::Ok);
        PrincipalId nil_actor{};
        REQUIRE(sync.RecordExport(nil_actor, "folder", "/tmp/invalid").error ==
            SyncError::InvalidArgument);
        const auto exported = sync.RecordExport(actor, channel, payload);
        REQUIRE(exported.Ok());
        const auto imported = sync.RecordImport(actor, "folder", "/tmp/incoming");
        REQUIRE(imported.Ok());
        const auto entries = sync.List();
        REQUIRE(entries.Ok() && entries.value.size() == 2);
        REQUIRE(entries.value[0].channel == channel);
        REQUIRE(entries.value[0].payload_ref == payload);
        REQUIRE(entries.value[1].direction == SyncDirection::Import);
        sync.Close();
    }

    {
        SyncService sync;
        REQUIRE(sync.Open(root / "valid") == SyncError::Ok);
        const auto entries = sync.List();
        REQUIRE(entries.Ok() && entries.value.size() == 2);
        REQUIRE(entries.value[0].channel == channel);
        REQUIRE(entries.value[0].payload_ref == payload);
        sync.Close();
    }

#ifndef _WIN32
    {
        struct stat metadata{};
        REQUIRE(::stat((root / "valid" / "sync_journal.dat").c_str(), &metadata) == 0);
        REQUIRE((metadata.st_mode & 0077) == 0);
        REQUIRE(::stat((root / "valid").c_str(), &metadata) == 0);
        REQUIRE((metadata.st_mode & 0077) == 0);
    }
#endif

    {
        const auto corrupt = root / "corrupt";
        std::filesystem::create_directories(corrupt);
        {
            std::ofstream output(corrupt / "sync_journal.dat", std::ios::binary);
            output << "not-a-valid-sync-record\n";
        }
        SyncService sync;
        REQUIRE(sync.Open(corrupt) == SyncError::StorageFailure);
        REQUIRE(sync.List().error == SyncError::StorageFailure);
    }

    {
        const auto truncated = root / "truncated";
        std::filesystem::create_directories(truncated);
        {
            std::ofstream output(truncated / "sync_journal.dat", std::ios::binary);
            output << "partial-record-without-terminator";
        }
        SyncService sync;
        REQUIRE(sync.Open(truncated) == SyncError::StorageFailure);
    }

    {
        const auto duplicate = root / "duplicate";
        std::filesystem::create_directories(duplicate);
        std::string record;
        {
            std::ifstream input(root / "valid" / "sync_journal.dat", std::ios::binary);
            std::getline(input, record);
            REQUIRE(!record.empty());
        }
        {
            std::ofstream output(duplicate / "sync_journal.dat", std::ios::binary);
            output << record << '\n' << record << '\n';
        }
        SyncService sync;
        REQUIRE(sync.Open(duplicate) == SyncError::StorageFailure);
    }

#ifndef _WIN32
    {
        const auto unsafe = root / "symlink";
        std::filesystem::create_directories(unsafe);
        const auto target = root / "victim";
        {
            std::ofstream output(target);
            output << "must remain unchanged\n";
        }
        std::filesystem::create_symlink(target, unsafe / "sync_journal.dat", ec);
        REQUIRE(!ec);
        SyncService sync;
        REQUIRE(sync.Open(unsafe) == SyncError::StorageFailure);
        std::ifstream input(target);
        std::string line;
        std::getline(input, line);
        REQUIRE(line == "must remain unchanged");
    }
#endif

    std::filesystem::remove_all(root, ec);
    std::cout << "sync_service_smoke_test: OK\n";
    return 0;
}
