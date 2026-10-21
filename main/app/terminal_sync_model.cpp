#include "app/terminal_sync_model.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace spark::app {
namespace {

constexpr std::uint64_t kFnvOffset = 1469598103934665603ULL;
constexpr std::uint64_t kFnvPrime = 1099511628211ULL;

void fingerprint_bytes(
    std::uint64_t& fingerprint,
    const void* data,
    std::size_t size)
{
    const auto* bytes = static_cast<const unsigned char*>(data);
    for (std::size_t index = 0U; index < size; ++index) {
        fingerprint ^= bytes[index];
        fingerprint *= kFnvPrime;
    }
}

void fingerprint_string(std::uint64_t& fingerprint, const char* value)
{
    const char* safe = value == nullptr ? "" : value;
    fingerprint_bytes(fingerprint, safe, std::strlen(safe) + 1U);
}

template <typename T>
void fingerprint_value(std::uint64_t& fingerprint, const T& value)
{
    fingerprint_bytes(fingerprint, &value, sizeof(value));
}

void copy_full_title(char* output, std::size_t size, const char* source)
{
    if (output == nullptr || size == 0U) return;
    output[0] = '\0';
    if (source == nullptr) return;
    const std::size_t bytes = std::strlen(source);
    const std::size_t copied = std::min(bytes, size - 1U);
    std::memcpy(output, source, copied);
    output[copied] = '\0';
}

}  // namespace

std::uint64_t terminal_snapshot_content_fingerprint(const TerminalSnapshot& snapshot)
{
    std::uint64_t fingerprint = kFnvOffset;
    fingerprint_string(fingerprint, snapshot.current_plan_time_range);
    fingerprint_string(fingerprint, snapshot.current_plan_title);
    fingerprint_string(fingerprint, snapshot.next_plan_time_range);
    fingerprint_string(fingerprint, snapshot.next_plan_title);
    fingerprint_value(fingerprint, snapshot.schedule_count);
    fingerprint_value(fingerprint, snapshot.schedule_current_index);
    for (std::size_t index = 0U; index < snapshot.schedule_count; ++index) {
        fingerprint_string(fingerprint, snapshot.schedule[index].time);
        fingerprint_string(fingerprint, snapshot.schedule[index].title);
    }
    fingerprint_string(fingerprint, snapshot.schedule_range);
    fingerprint_value(fingerprint, snapshot.completed_focus_seconds);
    fingerprint_value(fingerprint, snapshot.completed_count);
    fingerprint_value(fingerprint, snapshot.streak_days);
    fingerprint_value(fingerprint, snapshot.streak_days_known);
    fingerprint_value(fingerprint, snapshot.statistics_known);
    fingerprint_value(fingerprint, snapshot.weekly_completed_focus_seconds);
    fingerprint_value(fingerprint, snapshot.weekly_completed_count);
    fingerprint_value(fingerprint, snapshot.weekly_elapsed_natural_days);
    fingerprint_value(fingerprint, snapshot.weekly_stats_available);
    fingerprint_value(fingerprint, snapshot.active_focus_available);
    fingerprint_value(fingerprint, snapshot.active_focus_id);
    fingerprint_value(fingerprint, snapshot.active_focus_version);
    fingerprint_string(fingerprint, snapshot.active_focus_activity_code);
    fingerprint_string(fingerprint, snapshot.active_focus_label);
    return fingerprint;
}

bool apply_complete_terminal_snapshot(
    TerminalSnapshot& published,
    const TerminalSnapshot& candidate,
    std::uint32_t& revision)
{
    const bool changed = terminal_snapshot_content_fingerprint(published) !=
        terminal_snapshot_content_fingerprint(candidate);
    if (changed) ++revision;
    published = candidate;
    published.revision = revision;
    return changed;
}

void rebuild_business_snapshot(
    TerminalSnapshot& snapshot,
    const TerminalPlan* plans,
    std::size_t plan_count,
    int current_slot,
    std::uint32_t completed_focus_seconds,
    std::uint32_t completed_count,
    std::uint32_t streak_days,
    bool streak_days_known,
    bool statistics_known,
    std::uint32_t weekly_completed_focus_seconds,
    std::uint32_t weekly_completed_count,
    std::uint8_t weekly_elapsed_natural_days,
    bool weekly_stats_available,
    bool live,
    bool online)
{
    if (plans == nullptr || plan_count == 0U || current_slot < 0 ||
        current_slot >= static_cast<int>(plan_count)) {
        return;
    }
    snapshot.source = live ? SnapshotSource::kDeviceApiLive
                           : (statistics_known ? SnapshotSource::kDeviceApiCached
                                               : SnapshotSource::kDeviceApiWaiting);
    snapshot.transport_online = online;
    snapshot.schedule_count = static_cast<std::uint8_t>(kMaximumScheduleItems);
    // Backend business slots run 04:00 -> next-day 04:00. Product UI is a
    // conventional 00:00 -> 24:00 timeline, so rotate slot order by two.
    snapshot.schedule_current_index = static_cast<std::uint8_t>(
        (std::min<int>(current_slot, static_cast<int>(kMaximumScheduleItems - 1U)) + 2) %
        static_cast<int>(kMaximumScheduleItems));
    for (std::size_t index = 0U; index < kMaximumScheduleItems; ++index) {
        snapshot.schedule[index] = {};
        const int business_slot = static_cast<int>((index + 10U) % kMaximumScheduleItems);
        const TerminalPlan* plan = nullptr;
        for (std::size_t candidate = 0U; candidate < plan_count; ++candidate) {
            if (plans[candidate].slot_order == business_slot) {
                plan = &plans[candidate];
                break;
            }
        }
        std::snprintf(
            snapshot.schedule[index].time,
            sizeof(snapshot.schedule[index].time),
            "%02u:00-%02u:00",
            static_cast<unsigned>(index * 2U),
            static_cast<unsigned>((index + 1U) * 2U));
        copy_full_title(
            snapshot.schedule[index].title,
            sizeof(snapshot.schedule[index].title),
            plan != nullptr && plan->has_content ? plan->content : "暂无");
    }

    const std::size_t current_index = snapshot.schedule_current_index;
    std::snprintf(
        snapshot.current_plan_time_range,
        sizeof(snapshot.current_plan_time_range),
        "%s",
        snapshot.schedule[current_index].time);
    copy_full_title(
        snapshot.current_plan_title,
        sizeof(snapshot.current_plan_title),
        snapshot.schedule[current_index].title);

    if (current_index + 1U < kMaximumScheduleItems) {
        std::snprintf(
            snapshot.next_plan_time_range,
            sizeof(snapshot.next_plan_time_range),
            "%s",
            snapshot.schedule[current_index + 1U].time);
        copy_full_title(
            snapshot.next_plan_title,
            sizeof(snapshot.next_plan_title),
            snapshot.schedule[current_index + 1U].title);
    } else {
        std::snprintf(
            snapshot.next_plan_time_range,
            sizeof(snapshot.next_plan_time_range),
            "--:-----:--");
        std::snprintf(snapshot.next_plan_title, sizeof(snapshot.next_plan_title), "暂无");
    }

    std::snprintf(
        snapshot.schedule_range,
        sizeof(snapshot.schedule_range),
        "%u / %u",
        static_cast<unsigned>(current_index + 1U),
        static_cast<unsigned>(kMaximumScheduleItems));
    snapshot.completed_focus_seconds = completed_focus_seconds;
    snapshot.completed_count = completed_count;
    snapshot.streak_days = streak_days;
    snapshot.streak_days_known = streak_days_known;
    snapshot.statistics_known = statistics_known;
    snapshot.weekly_completed_focus_seconds = weekly_completed_focus_seconds;
    snapshot.weekly_completed_count = weekly_completed_count;
    snapshot.weekly_elapsed_natural_days = weekly_elapsed_natural_days;
    snapshot.weekly_stats_available = weekly_stats_available;
}

const char* business_data_status(const TerminalSnapshot& snapshot)
{
    if (snapshot.source != SnapshotSource::kDeviceApiLive) {
        switch (snapshot.sync_failure) {
            case SyncFailure::kHttp: return "BACKEND OFFLINE";
            case SyncFailure::kDeviceAuth: return "DEVICE AUTH";
            case SyncFailure::kResponseContract: return "SYNC CONTRACT";
            case SyncFailure::kBackend: return "SYNC FAILED";
            case SyncFailure::kNone: break;
        }
    }
    switch (snapshot.source) {
        case SnapshotSource::kLocalFixture: return "DEMO DATA";
        case SnapshotSource::kDeviceApiWaiting:
            return snapshot.transport_online ? "SYNCING..." : "OFFLINE · NO DATA";
        case SnapshotSource::kDeviceApiLive: return "";
        case SnapshotSource::kDeviceApiCached:
            return snapshot.transport_online ? "STALE · RETRY" : "OFFLINE · STALE";
    }
    return "STALE";
}

}  // namespace spark::app
