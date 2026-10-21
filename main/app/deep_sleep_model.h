#pragma once

#include <cstdint>

namespace spark::app {

inline constexpr std::uint32_t kTimerPrewakeSeconds = 600U;
inline constexpr std::uint32_t kAlarmPrewakeSeconds = 30U;
inline constexpr std::uint32_t kDeepSleepRecordMagic = 0x53504B53U;  // SPKS
inline constexpr std::uint16_t kDeepSleepRecordVersion = 1U;

enum class DeepSleepRejectReason : std::uint8_t {
    kNone,
    kFeatureDisabled,
    kTimerTooClose,
    kTimerRinging,
    kAlarmWakeUnverified,
    kAlarmTooClose,
    kInvalidClock,
};

struct DeepSleepPlanInput {
    std::int64_t now_utc = 0;
    bool timer_running = false;
    bool timer_paused = false;
    bool timer_ringing = false;
    std::uint32_t timer_remaining_seconds = 0U;
    std::uint16_t timer_duration_minutes = 0U;
    bool has_future_alarm = false;
    std::uint32_t alarm_seconds_until = 0U;
    bool deep_sleep_enabled = true;
    bool timer_deep_sleep_enabled = true;
    bool alarm_deep_sleep_enabled = false;
};

struct DeepSleepPlan {
    bool allowed = false;
    DeepSleepRejectReason reject_reason = DeepSleepRejectReason::kNone;
    std::int64_t timer_wake_utc = 0;
    std::int64_t alarm_wake_utc = 0;
    std::int64_t selected_wake_utc = 0;
    std::uint32_t selected_sleep_seconds = 0U;
};

DeepSleepPlan make_deep_sleep_plan(const DeepSleepPlanInput& input);
const char* deep_sleep_reject_reason_name(DeepSleepRejectReason reason);

inline constexpr std::uint16_t kSleepRecordTimerActive = 1U << 0U;
inline constexpr std::uint16_t kSleepRecordTimerPaused = 1U << 1U;

struct DeepSleepRecord {
    std::uint32_t magic = 0U;
    std::uint16_t version = 0U;
    std::uint16_t flags = 0U;
    std::int64_t timer_deadline_utc = 0;
    std::int64_t sleep_started_utc = 0;
    std::int64_t planned_wake_utc = 0;
    std::uint32_t remaining_seconds_at_sleep = 0U;
    std::uint16_t timer_duration_minutes = 0U;
    std::uint16_t reserved = 0U;
    std::uint32_t checksum = 0U;
};

enum class TimerSleepRestoreState : std::uint8_t {
    kNone,
    kRunning,
    kPaused,
    kRinging,
};

struct TimerSleepRestore {
    TimerSleepRestoreState state = TimerSleepRestoreState::kNone;
    std::uint32_t remaining_seconds = 0U;
    std::uint16_t duration_minutes = 0U;
};

DeepSleepRecord make_deep_sleep_record(
    const DeepSleepPlanInput& input,
    const DeepSleepPlan& plan);
std::uint32_t deep_sleep_record_checksum(const DeepSleepRecord& record);
bool deep_sleep_record_valid(const DeepSleepRecord& record);
TimerSleepRestore restore_timer_from_deep_sleep_record(
    const DeepSleepRecord& record,
    bool deep_sleep_wake,
    std::int64_t now_utc);
void consume_deep_sleep_record(DeepSleepRecord& record);

}  // namespace spark::app
