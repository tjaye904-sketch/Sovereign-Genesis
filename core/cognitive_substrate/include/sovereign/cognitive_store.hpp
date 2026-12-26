#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>
struct sqlite3;
namespace sovereign::cognition {
inline constexpr std::uint32_t kIdentitySchemaVersion = 1;
inline constexpr std::uint32_t kCognitiveStateSchemaVersion = 1;
inline constexpr std::uint32_t kStorageSchemaVersion = 1;
enum class EventClass : std::uint8_t { Thought = 1, Proposal = 2, AuthorizationRecord = 3, ActionOutcome = 4, StateTransition = 5 };
struct SystemIdentity { std::string system_id; std::uint32_t schema_version{kIdentitySchemaVersion}; std::string created_at; };
struct CognitiveState { std::uint32_t schema_version{kCognitiveStateSchemaVersion}; std::uint64_t revision{0}; std::string document_json{"{}"}; std::string updated_at; };
struct EventInput {
    EventClass event_class{EventClass::Thought};
    std::string event_type, occurred_at, source_id, trust_label, provenance_json, payload_json;
};
struct EventRecord : EventInput {
    std::uint64_t sequence{0};
    std::string event_id, previous_hash, event_hash;
};
class CognitiveStore final {
public:
    static std::unique_ptr<CognitiveStore> Open(const std::filesystem::path& database_path);
    ~CognitiveStore();
    CognitiveStore(const CognitiveStore&) = delete;
    CognitiveStore& operator=(const CognitiveStore&) = delete;
    CognitiveStore(CognitiveStore&&) = delete;
    CognitiveStore& operator=(CognitiveStore&&) = delete;
    [[nodiscard]] SystemIdentity identity() const;
    [[nodiscard]] CognitiveState state() const;
    [[nodiscard]] std::vector<EventRecord> events(std::size_t limit = 1000U) const;
    [[nodiscard]] bool verify_integrity() const;
    // Records evidence only. AuthorizationRecord never grants authority.
    void append_event(const EventInput& event);
    // Optimistic state update and its history record commit atomically.
    [[nodiscard]] CognitiveState update_state(std::uint64_t expected_revision,
        const std::string& document_json, const std::string& updated_at);
private:
    explicit CognitiveStore(sqlite3* database) noexcept;
    void initialize_or_validate();
    void verify_integrity_or_throw() const;
    [[nodiscard]] EventRecord append_event_in_transaction(const EventInput& event);
    sqlite3* database_{nullptr};
};
[[nodiscard]] std::string utc_timestamp_now();
} // namespace sovereign::cognition
