#include "app/focus_outbox_model.h"

#include <cstddef>
#include <cstring>

namespace spark::app {
namespace {

bool terminated(const char* value, std::size_t capacity)
{
    return value != nullptr && std::memchr(value, '\0', capacity) != nullptr;
}

bool required_text(const char* value, std::size_t capacity)
{
    return value != nullptr && value[0] != '\0' && terminated(value, capacity);
}

FocusOutboxRecord* find_record(FocusOutboxData& data, const char* record_id)
{
    if (record_id == nullptr) return nullptr;
    for (std::size_t index = 0U; index < data.count; ++index) {
        if (std::strcmp(data.records[index].record_id, record_id) == 0) {
            return &data.records[index];
        }
    }
    return nullptr;
}

}  // namespace

std::uint32_t focus_outbox_checksum(const FocusOutboxData& data)
{
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(&data);
    constexpr std::size_t length = offsetof(FocusOutboxData, checksum);
    std::uint32_t hash = 2166136261U;
    for (std::size_t index = 0U; index < length; ++index) {
        hash ^= bytes[index];
        hash *= 16777619U;
    }
    return hash;
}

void seal_focus_outbox(FocusOutboxData& data)
{
    data.magic = kFocusOutboxMagic;
    data.version = kFocusOutboxVersion;
    data.bytes = sizeof(FocusOutboxData);
    data.reserved[0] = data.reserved[1] = data.reserved[2] = 0U;
    ++data.generation;
    data.checksum = focus_outbox_checksum(data);
}

bool focus_outbox_valid(const FocusOutboxData& data)
{
    if (data.magic != kFocusOutboxMagic || data.version != kFocusOutboxVersion ||
        data.bytes != sizeof(FocusOutboxData) || data.count > kFocusOutboxCapacity ||
        data.checksum != focus_outbox_checksum(data)) return false;
    for (std::size_t index = 0U; index < data.count; ++index) {
        const auto& record = data.records[index];
        if (!required_text(record.record_id, sizeof(record.record_id)) ||
            !required_text(record.activity_code, sizeof(record.activity_code)) ||
            !required_text(record.started_at, sizeof(record.started_at)) ||
            !terminated(record.subject_code, sizeof(record.subject_code)) ||
            (record.state != FocusRecordState::kRunning &&
             record.state != FocusRecordState::kCompleted)) return false;
        if (record.start_acknowledged && record.server_focus_id == 0U) return false;
        if (record.state == FocusRecordState::kCompleted &&
            (!required_text(record.complete_request_id, sizeof(record.complete_request_id)) ||
             !required_text(record.ended_at, sizeof(record.ended_at)))) return false;
    }
    return true;
}

bool focus_outbox_append(FocusOutboxData& data, const FocusOutboxRecord& record)
{
    if (data.count >= kFocusOutboxCapacity || record.record_id[0] == '\0') return false;
    for (std::size_t index = 0U; index < data.count; ++index) {
        if (std::strcmp(data.records[index].record_id, record.record_id) == 0) return false;
    }
    data.records[data.count++] = record;
    seal_focus_outbox(data);
    return focus_outbox_valid(data);
}

FocusSyncAction focus_outbox_next_action(
    const FocusOutboxData& data,
    std::size_t& record_index)
{
    for (std::size_t index = 0U; index < data.count; ++index) {
        const auto& record = data.records[index];
        if (!record.start_acknowledged) {
            record_index = index;
            return FocusSyncAction::kStart;
        }
        if (record.state == FocusRecordState::kCompleted) {
            record_index = index;
            return FocusSyncAction::kComplete;
        }
        // A synchronized RUNNING record is deliberately retained until a
        // matching COMPLETE is durably stored.
        break;
    }
    return FocusSyncAction::kNone;
}

bool focus_outbox_acknowledge_start(
    FocusOutboxData& data,
    const char* record_id,
    std::uint64_t server_focus_id,
    std::int32_t server_version)
{
    auto* record = find_record(data, record_id);
    if (record == nullptr || server_focus_id == 0U || server_version < 0) return false;
    record->server_focus_id = server_focus_id;
    record->server_version = server_version;
    record->start_acknowledged = true;
    seal_focus_outbox(data);
    return true;
}

bool focus_outbox_complete(
    FocusOutboxData& data,
    const char* record_id,
    const char* complete_request_id,
    std::uint64_t complete_sequence,
    const char* ended_at,
    std::uint32_t duration_seconds)
{
    auto* record = find_record(data, record_id);
    if (record == nullptr || record->state != FocusRecordState::kRunning ||
        !required_text(complete_request_id, 37U) ||
        !required_text(ended_at, 32U)) return false;
    std::memcpy(record->complete_request_id, complete_request_id, 37U);
    std::memcpy(record->ended_at, ended_at, 32U);
    record->complete_sequence = complete_sequence;
    record->duration_seconds = duration_seconds;
    record->state = FocusRecordState::kCompleted;
    seal_focus_outbox(data);
    return true;
}

bool focus_outbox_checkpoint(
    FocusOutboxData& data,
    const char* record_id,
    std::uint32_t duration_seconds)
{
    auto* record = find_record(data, record_id);
    if (record == nullptr || record->state != FocusRecordState::kRunning ||
        duration_seconds <= record->checkpoint_seconds) return false;
    record->checkpoint_seconds = duration_seconds;
    seal_focus_outbox(data);
    return true;
}

bool focus_outbox_remove(FocusOutboxData& data, const char* record_id)
{
    if (record_id == nullptr) return false;
    for (std::size_t index = 0U; index < data.count; ++index) {
        if (std::strcmp(data.records[index].record_id, record_id) != 0) continue;
        for (std::size_t move = index + 1U; move < data.count; ++move) {
            data.records[move - 1U] = data.records[move];
        }
        data.records[data.count - 1U] = {};
        --data.count;
        seal_focus_outbox(data);
        return true;
    }
    return false;
}

const FocusOutboxRecord* focus_outbox_running(const FocusOutboxData& data)
{
    for (std::size_t index = 0U; index < data.count; ++index) {
        if (data.records[index].state == FocusRecordState::kRunning) {
            return &data.records[index];
        }
    }
    return nullptr;
}

}  // namespace spark::app
