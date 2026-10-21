#include "app/deep_sleep_model.h"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <type_traits>

namespace spark::app {
namespace {

std::int64_t wake_at(std::int64_t now_utc, std::uint32_t delay_seconds)
{
    if (now_utc <= 0 ||
        now_utc > std::numeric_limits<std::int64_t>::max() - delay_seconds) {
        return 0;
    }
    return now_utc + static_cast<std::int64_t>(delay_seconds);
}

void hash_byte(std::uint32_t& hash, std::uint8_t value)
{
    hash ^= value;
    hash *= 16777619U;
}

template <typename T>
void hash_integer(std::uint32_t& hash, T value)
{
    using Unsigned = std::make_unsigned_t<T>;
    Unsigned bits = static_cast<Unsigned>(value);
    for (std::size_t index = 0U; index < sizeof(T); ++index) {
        hash_byte(hash, static_cast<std::uint8_t>(bits & 0xFFU));
        bits >>= 8U;
    }
}

}  // namespace

DeepSleepPlan make_deep_sleep_plan(const DeepSleepPlanInput& input)
{
    DeepSleepPlan plan{};
    if (!input.deep_sleep_enabled) {
        plan.reject_reason = DeepSleepRejectReason::kFeatureDisabled;
        return plan;
    }
    if (input.now_utc <= 0) {
        plan.reject_reason = DeepSleepRejectReason::kInvalidClock;
        return plan;
    }
    if (input.timer_ringing) {
        plan.reject_reason = DeepSleepRejectReason::kTimerRinging;
        return plan;
    }
    if (input.timer_running) {
        if (!input.timer_deep_sleep_enabled) {
            plan.reject_reason = DeepSleepRejectReason::kFeatureDisabled;
            return plan;
        }
        if (input.timer_remaining_seconds <= kTimerPrewakeSeconds) {
            plan.reject_reason = DeepSleepRejectReason::kTimerTooClose;
            return plan;
        }
        plan.timer_wake_utc = wake_at(
            input.now_utc,
            input.timer_remaining_seconds - kTimerPrewakeSeconds);
        if (plan.timer_wake_utc == 0) {
            plan.reject_reason = DeepSleepRejectReason::kInvalidClock;
            return plan;
        }
    }
    if (input.has_future_alarm) {
        if (!input.alarm_deep_sleep_enabled) {
            plan.reject_reason = DeepSleepRejectReason::kAlarmWakeUnverified;
            return plan;
        }
        if (input.alarm_seconds_until <= kAlarmPrewakeSeconds) {
            plan.reject_reason = DeepSleepRejectReason::kAlarmTooClose;
            return plan;
        }
        plan.alarm_wake_utc = wake_at(
            input.now_utc,
            input.alarm_seconds_until - kAlarmPrewakeSeconds);
        if (plan.alarm_wake_utc == 0) {
            plan.reject_reason = DeepSleepRejectReason::kInvalidClock;
            return plan;
        }
    }

    if (plan.timer_wake_utc != 0 && plan.alarm_wake_utc != 0) {
        plan.selected_wake_utc = std::min(plan.timer_wake_utc, plan.alarm_wake_utc);
    } else {
        plan.selected_wake_utc = std::max(plan.timer_wake_utc, plan.alarm_wake_utc);
    }
    if (plan.selected_wake_utc != 0) {
        const std::int64_t delay = plan.selected_wake_utc - input.now_utc;
        if (delay <= 0 || delay > static_cast<std::int64_t>(UINT32_MAX)) {
            plan.reject_reason = DeepSleepRejectReason::kInvalidClock;
            return plan;
        }
        plan.selected_sleep_seconds = static_cast<std::uint32_t>(delay);
    }
    plan.allowed = true;
    return plan;
}

const char* deep_sleep_reject_reason_name(DeepSleepRejectReason reason)
{
    switch (reason) {
        case DeepSleepRejectReason::kNone: return "NONE";
        case DeepSleepRejectReason::kFeatureDisabled: return "FEATURE_DISABLED";
        case DeepSleepRejectReason::kTimerTooClose: return "TIMER_UNDER_10MIN";
        case DeepSleepRejectReason::kTimerRinging: return "TIMER_RINGING";
        case DeepSleepRejectReason::kAlarmWakeUnverified: return "ALARM_WAKE_UNVERIFIED";
        case DeepSleepRejectReason::kAlarmTooClose: return "ALARM_TOO_CLOSE";
        case DeepSleepRejectReason::kInvalidClock: return "INVALID_CLOCK";
    }
    return "UNKNOWN";
}

std::uint32_t deep_sleep_record_checksum(const DeepSleepRecord& record)
{
    std::uint32_t hash = 2166136261U;
    hash_integer(hash, record.magic);
    hash_integer(hash, record.version);
    hash_integer(hash, record.flags);
    hash_integer(hash, record.timer_deadline_utc);
    hash_integer(hash, record.sleep_started_utc);
    hash_integer(hash, record.planned_wake_utc);
    hash_integer(hash, record.remaining_seconds_at_sleep);
    hash_integer(hash, record.timer_duration_minutes);
    hash_integer(hash, record.reserved);
    return hash;
}

DeepSleepRecord make_deep_sleep_record(
    const DeepSleepPlanInput& input,
    const DeepSleepPlan& plan)
{
    DeepSleepRecord record{};
    if (!plan.allowed || input.now_utc <= 0) return record;
    record.magic = kDeepSleepRecordMagic;
    record.version = kDeepSleepRecordVersion;
    record.sleep_started_utc = input.now_utc;
    record.planned_wake_utc = plan.selected_wake_utc;
    if (input.timer_running || input.timer_paused) {
        record.flags |= kSleepRecordTimerActive;
        if (input.timer_paused) record.flags |= kSleepRecordTimerPaused;
        record.remaining_seconds_at_sleep = input.timer_remaining_seconds;
        record.timer_duration_minutes = input.timer_duration_minutes;
        if (input.timer_running) {
            record.timer_deadline_utc = wake_at(
                input.now_utc, input.timer_remaining_seconds);
        }
    }
    record.checksum = deep_sleep_record_checksum(record);
    return record;
}

bool deep_sleep_record_valid(const DeepSleepRecord& record)
{
    if (record.magic != kDeepSleepRecordMagic ||
        record.version != kDeepSleepRecordVersion ||
        record.sleep_started_utc <= 0 ||
        record.planned_wake_utc < 0 ||
        record.reserved != 0U ||
        record.checksum != deep_sleep_record_checksum(record)) {
        return false;
    }
    const bool active = (record.flags & kSleepRecordTimerActive) != 0U;
    const bool paused = (record.flags & kSleepRecordTimerPaused) != 0U;
    if ((record.flags & ~(kSleepRecordTimerActive | kSleepRecordTimerPaused)) != 0U ||
        (paused && !active)) {
        return false;
    }
    if (!active) {
        return record.timer_deadline_utc == 0 &&
               record.remaining_seconds_at_sleep == 0U &&
               record.timer_duration_minutes == 0U;
    }
    if (record.remaining_seconds_at_sleep == 0U ||
        record.timer_duration_minutes == 0U ||
        record.timer_duration_minutes > 180U) {
        return false;
    }
    return paused
        ? record.timer_deadline_utc == 0
        : record.timer_deadline_utc > record.sleep_started_utc;
}

TimerSleepRestore restore_timer_from_deep_sleep_record(
    const DeepSleepRecord& record,
    bool deep_sleep_wake,
    std::int64_t now_utc)
{
    TimerSleepRestore restore{};
    if (!deep_sleep_wake || now_utc <= 0 || !deep_sleep_record_valid(record) ||
        (record.flags & kSleepRecordTimerActive) == 0U) {
        return restore;
    }
    restore.duration_minutes = record.timer_duration_minutes;
    if ((record.flags & kSleepRecordTimerPaused) != 0U) {
        restore.state = TimerSleepRestoreState::kPaused;
        restore.remaining_seconds = record.remaining_seconds_at_sleep;
        return restore;
    }
    const std::int64_t remaining = record.timer_deadline_utc - now_utc;
    if (remaining <= 0) {
        restore.state = TimerSleepRestoreState::kRinging;
        return restore;
    }
    restore.state = TimerSleepRestoreState::kRunning;
    restore.remaining_seconds = static_cast<std::uint32_t>(
        std::min<std::int64_t>(remaining, UINT32_MAX));
    return restore;
}

void consume_deep_sleep_record(DeepSleepRecord& record)
{
    record = {};
}

}  // namespace spark::app
