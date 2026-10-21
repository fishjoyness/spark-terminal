#pragma once

#include <cstdint>

namespace spark::app {

enum class SnapshotSource : uint8_t {
    kLocalFixture,
    kDeviceApiWaiting,
    kDeviceApiLive,
    kDeviceApiCached,
};

enum class SyncFailure : uint8_t {
    kNone,
    kHttp,
    kDeviceAuth,
    kResponseContract,
    kBackend,
};

struct ScheduleSnapshotItem {
    char time[16]{};
    char title[2049]{};
};

inline constexpr std::size_t kMaximumScheduleItems = 12U;

// Owned strings keep the UI independent from the lifetime and locking rules of
// the selected data source. A complete snapshot is small enough to copy when a
// page is redrawn, while the LCD framebuffer remains the only large UI buffer.
struct TerminalSnapshot {
    // Diagnostic metadata is copied with the snapshot but intentionally is
    // not part of the business-content fingerprint.
    std::uint32_t revision = 0U;
    char plans_version[40]{};
    SnapshotSource source = SnapshotSource::kLocalFixture;
    char business_date[11]{};
    char date_and_weekday[32]{};
    char time[8]{};
    char current_plan_time_range[24]{};
    char current_plan_title[2049]{};
    char next_plan_time_range[24]{};
    char next_plan_title[2049]{};
    ScheduleSnapshotItem schedule[kMaximumScheduleItems]{};
    std::uint8_t schedule_count = 0U;
    std::uint8_t schedule_current_index = 0U;
    char schedule_range[24]{};
    uint32_t completed_focus_seconds = 0;
    uint32_t completed_count = 0;
    uint32_t streak_days = 0;
    bool streak_days_known = false;
    bool statistics_known = false;
    uint32_t weekly_completed_focus_seconds = 0;
    uint32_t weekly_completed_count = 0;
    uint8_t weekly_elapsed_natural_days = 0;
    bool weekly_stats_available = false;
    bool active_focus_available = false;
    std::uint64_t active_focus_id = 0U;
    int active_focus_version = 0;
    char active_focus_activity_code[65]{};
    char active_focus_label[97]{};
    std::uint32_t active_focus_elapsed_seconds = 0U;
    bool transport_online = false;
    SyncFailure sync_failure = SyncFailure::kNone;
};

}  // namespace spark::app
