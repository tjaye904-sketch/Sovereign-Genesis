#include "owner_face_template_store.hpp"
#include "test_require.hpp"

#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

using namespace sovereign::identity;

namespace
{
class FixedFaceKey final : public FaceTemplateKeyProvider
{
public:
    explicit FixedFaceKey(std::uint8_t seed)
    {
        for (std::size_t i = 0; i < key_.size(); ++i)
            key_[i] = static_cast<std::uint8_t>(seed + i);
    }

    bool ReadKey(std::array<std::uint8_t, 32>& key) const override
    {
        if (!available_)
            return false;
        key = key_;
        return true;
    }

    void Disable() { available_ = false; }

private:
    std::array<std::uint8_t, 32> key_{};
    bool available_{true};
};

std::vector<std::uint8_t> ReadBytes(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

void WriteBytes(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes)
{
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(reinterpret_cast<const char*>(bytes.data()),
        static_cast<std::streamsize>(bytes.size()));
}
}

int main()
{
    char directory_template[] = "/tmp/sovereign-face-template-test-XXXXXX";
    char* directory = mkdtemp(directory_template);
    REQUIRE(directory != nullptr);
    const std::filesystem::path root(directory);
    const auto cleanup = [&] {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    };

    FixedFaceKey key(0x31);
    OwnerFaceTemplateStore store(root / "templates", key);
    REQUIRE(store.Open() == IdentityError::Ok);
    struct stat directory_stat {};
    REQUIRE(stat((root / "templates").c_str(), &directory_stat) == 0);
    REQUIRE((directory_stat.st_mode & 0077) == 0);

    OwnerFaceTemplate enrolled;
    enrolled.model_id = "opencv-zoo-sface-2021dec";
    enrolled.created_unix_seconds = 1797390000;
    enrolled.embedding.resize(128);
    for (std::size_t i = 0; i < enrolled.embedding.size(); ++i)
        enrolled.embedding[i] = static_cast<float>(i + 1) / 128.0F;

    REQUIRE(store.Store("owner-face-primary", enrolled).Ok());
    REQUIRE(store.Exists("owner-face-primary"));

    std::filesystem::path encrypted_path;
    for (const auto& entry : std::filesystem::directory_iterator(root / "templates"))
    {
        if (entry.is_regular_file() && entry.path().extension() == ".oft")
            encrypted_path = entry.path();
    }
    REQUIRE(!encrypted_path.empty());
    struct stat file_stat {};
    REQUIRE(stat(encrypted_path.c_str(), &file_stat) == 0);
    REQUIRE((file_stat.st_mode & 0077) == 0);

    const auto ciphertext = ReadBytes(encrypted_path);
    REQUIRE(ciphertext.size() > 64);
    const std::string ciphertext_text(ciphertext.begin(), ciphertext.end());
    REQUIRE(ciphertext_text.find(enrolled.model_id) == std::string::npos);
    REQUIRE(ciphertext_text.find("owner-face-primary") == std::string::npos);

    auto loaded = store.Load("owner-face-primary");
    REQUIRE(loaded.Ok());
    REQUIRE(loaded.value.model_id == enrolled.model_id);
    REQUIRE(loaded.value.created_unix_seconds == enrolled.created_unix_seconds);
    REQUIRE(loaded.value.embedding.size() == enrolled.embedding.size());
    for (std::size_t i = 0; i < enrolled.embedding.size(); ++i)
        REQUIRE(loaded.value.embedding[i] == enrolled.embedding[i]);

    REQUIRE(store.Load("different-credential").error == IdentityError::NotFound);
    REQUIRE(store.Store("../invalid", enrolled).error == IdentityError::InvalidArgument);

    FixedFaceKey wrong_key(0x71);
    OwnerFaceTemplateStore wrong_key_store(root / "templates", wrong_key);
    REQUIRE(wrong_key_store.Open() == IdentityError::Ok);
    REQUIRE(wrong_key_store.Load("owner-face-primary").error == IdentityError::CryptoFailure);

    auto tampered = ciphertext;
    tampered.back() ^= 0x80;
    WriteBytes(encrypted_path, tampered);
    REQUIRE(store.Load("owner-face-primary").error == IdentityError::CryptoFailure);
    WriteBytes(encrypted_path, ciphertext);
    REQUIRE(store.Load("owner-face-primary").Ok());

    OwnerFaceTemplate invalid = enrolled;
    invalid.embedding[0] = std::numeric_limits<float>::quiet_NaN();
    REQUIRE(store.Store("owner-face-invalid", invalid).error == IdentityError::InvalidArgument);

    REQUIRE(store.Revoke("owner-face-primary").Ok());
    REQUIRE(!store.Exists("owner-face-primary"));
    REQUIRE(store.Load("owner-face-primary").error == IdentityError::NotFound);
    REQUIRE(store.Revoke("owner-face-primary").Ok());

    // The systemd credential reader accepts only a protected, exact-size key.
    const auto credential_path = root / "runtime-key";
    {
        std::ofstream output(credential_path, std::ios::binary);
        const std::array<char, 32> bytes{};
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    REQUIRE(chmod(credential_path.c_str(), 0600) == 0);
    SystemdCredentialFaceTemplateKeyProvider credential_key(credential_path);
    std::array<std::uint8_t, 32> read_key{};
    REQUIRE(credential_key.ReadKey(read_key));
    REQUIRE(chmod(credential_path.c_str(), 0644) == 0);
    REQUIRE(!credential_key.ReadKey(read_key));

    cleanup();
    std::cout << "identity_face_template_store_smoke_test: PASS (AES-256-GCM, owner-only atomic storage, tamper rejection, credential binding, key failure, and revocation)\n";
    return 0;
}
