#include "audit_log.hpp"
#include "test_require.hpp"

#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <stdexcept>
#include <utility>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>

using namespace sovereign::audit;

namespace
{
int FailRandomBytes(unsigned char*, int) { return 0; }

std::string FnvHex(const std::string& value)
{
    std::uint64_t hash = 14695981039346656037ull;
    for (unsigned char c : value)
    {
        hash ^= c;
        hash *= 1099511628211ull;
    }
    static constexpr char digits[] = "0123456789abcdef";
    std::string out(16, '0');
    for (int i = 15; i >= 0; --i)
    {
        out[static_cast<std::size_t>(i)] = digits[hash & 0x0fU];
        hash >>= 4;
    }
    return out;
}

std::string Read(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void Write(const std::filesystem::path& path, const std::string& value)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(value.data(), static_cast<std::streamsize>(value.size()));
}
}

int main()
{
    char directory_template[] = "/tmp/sovereign-audit-test-XXXXXX";
    char* directory = mkdtemp(directory_template);
    REQUIRE(directory != nullptr);
    const std::filesystem::path root(directory);
    const auto cleanup = [&] { std::error_code ec; std::filesystem::remove_all(root, ec); };
    const auto data_path = root / "audit.dat";
    const auto chain_path = root / "audit.chain";

    AuditEntry first;
    first.category = "governance";
    first.action = "owner_approved";
    first.subject = "decision-1";
    first.detail = "approved";
    AuditEntry second;
    second.category = "runtime";
    second.action = "session_revoked";
    second.subject = "provider/session";
    second.detail = "owner-approved";

    {
        AuditLog failed_log(&FailRandomBytes);
        REQUIRE(failed_log.Open(root / "entropy-failure") == AuditError::Ok);
        auto failed_append = failed_log.Append(first);
        REQUIRE(failed_append.error == AuditError::EntropyUnavailable);
        REQUIRE(failed_log.List().value.empty());
        failed_log.Close();
    }
    {
        AuditLog observed_log;
        std::vector<std::pair<AuditOperation, AuditError>> observations;
        observed_log.SetObserver([&](AuditOperation operation, AuditError error) {
            // Re-entering the log proves callbacks execute after the audit mutex is released.
            static_cast<void>(observed_log.List(1));
            observations.emplace_back(operation, error);
        });
        REQUIRE(observed_log.Open(root / "observer") == AuditError::Ok);
        REQUIRE(observed_log.Append(first).Ok());
        const auto verified = observed_log.VerifyChain();
        REQUIRE(verified.Ok() && verified.value);
        AuditEntry invalid;
        REQUIRE(observed_log.Append(invalid).error == AuditError::InvalidArgument);
        REQUIRE(observations.size() == 4);
        REQUIRE((observations[0] == std::pair{AuditOperation::Open, AuditError::Ok}));
        REQUIRE((observations[1] == std::pair{AuditOperation::Append, AuditError::Ok}));
        REQUIRE((observations[2] == std::pair{AuditOperation::VerifyChain, AuditError::Ok}));
        REQUIRE((observations[3] == std::pair{AuditOperation::Append, AuditError::InvalidArgument}));
        observed_log.Close();
    }
    {
        AuditLog observer_failure_log;
        observer_failure_log.SetObserver([](AuditOperation, AuditError) {
            throw std::runtime_error("observer failure");
        });
        REQUIRE(observer_failure_log.Open(root / "observer-failure") == AuditError::Ok);
        REQUIRE(observer_failure_log.Append(first).Ok());
        REQUIRE(observer_failure_log.VerifyChain().value);
        observer_failure_log.Close();
    }
    {
        AuditLog log;
        REQUIRE(log.Open(root) == AuditError::Ok);
        struct stat directory_stat {};
        REQUIRE(stat(root.c_str(), &directory_stat) == 0);
        REQUIRE((directory_stat.st_mode & 0077) == 0);
        REQUIRE(log.Append(first).Ok());
        REQUIRE(log.Append(second).Ok());
        struct stat data_stat {};
        struct stat chain_stat {};
        REQUIRE(stat(data_path.c_str(), &data_stat) == 0);
        REQUIRE(stat(chain_path.c_str(), &chain_stat) == 0);
        REQUIRE((data_stat.st_mode & 0077) == 0);
        REQUIRE((chain_stat.st_mode & 0077) == 0);
        auto verified = log.VerifyChain();
        REQUIRE(verified.Ok() && verified.value);
        auto tip = log.ChainTip();
        REQUIRE(tip.Ok() && tip.value.size() == 64);
        log.Close();
    }
    {
        AuditLog log;
        REQUIRE(log.Open(root) == AuditError::Ok);
        auto list = log.List(10);
        REQUIRE(list.Ok() && list.value.size() == 2);
        auto verified = log.VerifyChain();
        REQUIRE(verified.Ok() && verified.value);
        log.Close();
    }

    // Data-only edits, chain edits, extra chain records, and missing chain
    // records all fail closed at Open and cannot be extended.
    {
        const auto original = Read(data_path);
        auto tampered = original;
        const auto position = tampered.find("owner_approved");
        REQUIRE(position != std::string::npos);
        tampered.replace(position, std::string("owner_approved").size(), "owner_rejected");
        Write(data_path, tampered);
        AuditLog log;
        std::vector<std::pair<AuditOperation, AuditError>> observations;
        log.SetObserver([&](AuditOperation operation, AuditError error) {
            observations.emplace_back(operation, error);
        });
        REQUIRE(log.Open(root) == AuditError::IntegrityFailure);
        REQUIRE(observations.size() == 1);
        REQUIRE((observations[0] == std::pair{AuditOperation::Open, AuditError::IntegrityFailure}));
        REQUIRE(!log.Append(first).Ok());
        Write(data_path, original);
    }
    {
        const auto original = Read(data_path);
        AuditLog log;
        std::vector<std::pair<AuditOperation, AuditError>> observations;
        log.SetObserver([&](AuditOperation operation, AuditError error) {
            observations.emplace_back(operation, error);
        });
        REQUIRE(log.Open(root) == AuditError::Ok);
        auto tampered = original;
        const auto position = tampered.find("owner_approved");
        REQUIRE(position != std::string::npos);
        tampered.replace(position, std::string("owner_approved").size(), "owner_rejected");
        Write(data_path, tampered);
        const auto verified = log.VerifyChain();
        REQUIRE(verified.Ok() && !verified.value);
        REQUIRE(observations.size() == 2);
        REQUIRE((observations[1] == std::pair{AuditOperation::VerifyChain, AuditError::IntegrityFailure}));
        Write(data_path, original);
        log.Close();
    }
    {
        const auto original = Read(chain_path);
        auto tampered = original;
        const auto separator = tampered.find('|');
        REQUIRE(separator != std::string::npos);
        const auto digest = tampered.find('|', separator + 1);
        REQUIRE(digest != std::string::npos && digest + 2 < tampered.size());
        tampered[digest + 1] = tampered[digest + 1] == '0' ? '1' : '0';
        Write(chain_path, tampered);
        AuditLog log;
        REQUIRE(log.Open(root) == AuditError::IntegrityFailure);
        Write(chain_path, original);
    }
    {
        const auto original = Read(chain_path);
        Write(chain_path, original + "genesis|0000000000000000\n");
        AuditLog log;
        REQUIRE(log.Open(root) == AuditError::IntegrityFailure);
        Write(chain_path, original);
    }
    {
        const auto original = Read(chain_path);
        std::filesystem::remove(chain_path);
        AuditLog log;
        REQUIRE(log.Open(root) == AuditError::IntegrityFailure);
        Write(chain_path, original);
    }

    // Legacy FNV chains remain readable; the next append starts a SHA-256
    // segment chained to the legacy tip so existing installations migrate
    // without discarding their audit history.
    const auto legacy_root = root / "legacy";
    std::filesystem::create_directories(legacy_root);
    const std::string legacy_line =
        "00000000000000000000000000000001|1|legacy|imported|00000000000000000000000000000000|subject|detail";
    Write(legacy_root / "audit.dat", legacy_line + "\n");
    const auto legacy_tip = FnvHex("genesis|" + legacy_line);
    Write(legacy_root / "audit.chain", "genesis|" + legacy_tip + "\n");
    {
        AuditLog log;
        REQUIRE(log.Open(legacy_root) == AuditError::Ok);
        REQUIRE(log.VerifyChain().value);
        AuditEntry next;
        next.category = "legacy";
        next.action = "continued";
        REQUIRE(log.Append(next).Ok());
        REQUIRE(log.VerifyChain().value);
        const auto chain = Read(legacy_root / "audit.chain");
        const auto first_newline = chain.find('\n');
        REQUIRE(first_newline != std::string::npos);
        const auto second_line = chain.substr(first_newline + 1);
        const auto separator = second_line.find('|');
        REQUIRE(separator != std::string::npos);
        REQUIRE(second_line.substr(separator + 1, 64).size() == 64);
    }

    cleanup();
    std::cout << "audit_log_smoke_test: PASS (SHA-256 chaining, legacy FNV continuity, exact record counts, tamper rejection, and owner-only directory permissions)\n";
    return 0;
}
