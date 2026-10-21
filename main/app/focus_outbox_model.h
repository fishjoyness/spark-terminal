#pragma once

#include <cstddef>
#include <cstdint>

namespace spark::app {

inline constexpr std::uint32_t kFocusOutboxMagic = 0x53464F42U;  // SFOB
inline constexpr std::uint16_t kFocusOutboxVersion = 1U;
inline constexpr std::size_t kFocusOutboxCapacity = 4U;

enum class FocusRecordState : std::uint8_t {
    kRunning = 1,
    kCompleted = 2,
};

enum class FocusSyncAction : std::uint8_t {
    kNone,
    kStart,
    kComplete,
};

struct FocusOutboxRecord {
    char record_id[37]{};              // START clientRequestId
    char complete_request_id[37]{};    // COMPLETE clientRequestId
    char subject_code[65]{};
    char activity_code[65]{};
    char started_at[32]{};
    char ended_at[32]{};
    std::uint64_t start_sequence = 0U;
    std::uint64_t complete_sequence = 0U;
    std::uint64_t server_focus_id = 0U;
    std::int32_t server_version = 0;
    std::uint32_t duration_seconds = 0U;
    std::uint32_t checkpoint_seconds = 0U;
    FocusRecordState state = FocusRecordState::kRunning;
    bool start_acknowledged = false;
    std::uint8_t reserved[2]{};
};

struct FocusOutboxData {
    std::uint32_t magic = kFocusOutboxMagic;
    std::uint16_t version = kFocusOutboxVersion;
    std::uint16_t bytes = 0U;
    std::uint32_t generation = 0U;
    std::uint8_t count = 0U;
    std::uint8_t reserved[3]{};
    FocusOutboxRecord records[kFocusOutboxCapacity]{};
    std::uint32_t checksum = 0U;
};

std::uint32_t focus_outbox_checksum(const FocusOutboxData& data);
void seal_focus_outbox(FocusOutboxData& data);
bool focus_outbox_valid(const FocusOutboxData& data);
bool focus_outbox_append(FocusOutboxData& data, const FocusOutboxRecord& record);
FocusSyncAction focus_outbox_next_action(
    const FocusOutboxData& data,
    std::size_t& record_index);
bool focus_outbox_acknowledge_start(
    FocusOutboxData& data,
    const char* record_id,
    std::uint64_t server_focus_id,
    std::int32_t server_version);
bool focus_outbox_complete(
    FocusOutboxData& data,
    const char* record_id,
    const char* complete_request_id,
    std::uint64_t complete_sequence,
    const char* ended_at,
    std::uint32_t duration_seconds);
bool focus_outbox_checkpoint(
    FocusOutboxData& data,
    const char* record_id,
    std::uint32_t duration_seconds);
bool focus_outbox_remove(FocusOutboxData& data, const char* record_id);
const FocusOutboxRecord* focus_outbox_running(const FocusOutboxData& data);

}  // namespace spark::app
