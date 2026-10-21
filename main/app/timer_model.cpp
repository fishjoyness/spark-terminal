#include "app/timer_model.h"

#include <algorithm>
#include <limits>

namespace spark::app {

std::uint16_t sanitize_timer_minutes(std::uint32_t minutes, bool value_present)
{
    if (!value_present || minutes < kMinimumTimerMinutes ||
        minutes > kMaximumTimerMinutes) {
        return kDefaultTimerMinutes;
    }
    return static_cast<std::uint16_t>(minutes);
}

void TimerModel::configure_last_minutes(std::uint32_t minutes, bool value_present)
{
    last_minutes_ = sanitize_timer_minutes(minutes, value_present);
    selected_minutes_ = last_minutes_;
    duration_minutes_ = last_minutes_;
}

void TimerModel::begin_setting()
{
    selected_minutes_ = last_minutes_;
}

bool TimerModel::adjust_minutes(int detents)
{
    const int previous = selected_minutes_;
    const int adjusted = std::clamp(
        previous + detents,
        static_cast<int>(kMinimumTimerMinutes),
        static_cast<int>(kMaximumTimerMinutes));
    selected_minutes_ = static_cast<std::uint16_t>(adjusted);
    return adjusted != previous;
}

bool TimerModel::start(std::int64_t now_us)
{
    if (now_us < 0) return false;
    const std::int64_t duration_us =
        static_cast<std::int64_t>(selected_minutes_) * 60LL * 1000000LL;
    if (now_us > std::numeric_limits<std::int64_t>::max() - duration_us) return false;
    last_minutes_ = selected_minutes_;
    duration_minutes_ = selected_minutes_;
    end_us_ = now_us + duration_us;
    paused_remaining_us_ = 0;
    running_ = true;
    paused_ = false;
    alarm_active_ = false;
    return true;
}

bool TimerModel::pause(std::int64_t now_us)
{
    if (!running_ || now_us < 0 || now_us >= end_us_) return false;
    paused_remaining_us_ = end_us_ - now_us;
    end_us_ = 0;
    running_ = false;
    paused_ = true;
    return true;
}

bool TimerModel::resume(std::int64_t now_us)
{
    if (!paused_ || paused_remaining_us_ <= 0 || now_us < 0 ||
        now_us > std::numeric_limits<std::int64_t>::max() - paused_remaining_us_) {
        return false;
    }
    end_us_ = now_us + paused_remaining_us_;
    paused_remaining_us_ = 0;
    paused_ = false;
    running_ = true;
    return true;
}

bool TimerModel::restore_running(
    std::uint16_t duration_minutes,
    std::uint32_t remaining_seconds,
    std::int64_t now_us)
{
    if (sanitize_timer_minutes(duration_minutes) != duration_minutes ||
        remaining_seconds == 0U || now_us < 0) return false;
    const std::int64_t remaining_us =
        static_cast<std::int64_t>(remaining_seconds) * 1000000LL;
    if (now_us > std::numeric_limits<std::int64_t>::max() - remaining_us) return false;
    last_minutes_ = duration_minutes;
    selected_minutes_ = duration_minutes;
    duration_minutes_ = duration_minutes;
    end_us_ = now_us + remaining_us;
    paused_remaining_us_ = 0;
    running_ = true;
    paused_ = false;
    alarm_active_ = false;
    return true;
}

bool TimerModel::restore_paused(
    std::uint16_t duration_minutes,
    std::uint32_t remaining_seconds)
{
    if (sanitize_timer_minutes(duration_minutes) != duration_minutes ||
        remaining_seconds == 0U) return false;
    last_minutes_ = duration_minutes;
    selected_minutes_ = duration_minutes;
    duration_minutes_ = duration_minutes;
    end_us_ = 0;
    paused_remaining_us_ =
        static_cast<std::int64_t>(remaining_seconds) * 1000000LL;
    running_ = false;
    paused_ = true;
    alarm_active_ = false;
    return true;
}

bool TimerModel::restore_ringing(std::uint16_t duration_minutes)
{
    if (sanitize_timer_minutes(duration_minutes) != duration_minutes) return false;
    last_minutes_ = duration_minutes;
    selected_minutes_ = duration_minutes;
    duration_minutes_ = duration_minutes;
    end_us_ = 0;
    paused_remaining_us_ = 0;
    running_ = false;
    paused_ = false;
    alarm_active_ = true;
    return true;
}

void TimerModel::cancel()
{
    end_us_ = 0;
    paused_remaining_us_ = 0;
    running_ = false;
    paused_ = false;
    alarm_active_ = false;
}

bool TimerModel::update(std::int64_t now_us)
{
    if (!running_ || now_us < end_us_) return false;
    running_ = false;
    alarm_active_ = true;
    return true;
}

void TimerModel::dismiss_alarm()
{
    alarm_active_ = false;
    end_us_ = 0;
}

std::uint16_t TimerModel::last_minutes() const { return last_minutes_; }
std::uint16_t TimerModel::selected_minutes() const { return selected_minutes_; }
std::uint16_t TimerModel::duration_minutes() const { return duration_minutes_; }
std::int64_t TimerModel::end_us() const { return end_us_; }
std::int64_t TimerModel::paused_remaining_us() const { return paused_remaining_us_; }

std::uint32_t TimerModel::remaining_seconds(std::int64_t now_us) const
{
    const std::int64_t remaining_us = paused_
        ? paused_remaining_us_
        : (running_ && now_us < end_us_ ? end_us_ - now_us : 0);
    if (remaining_us <= 0) return 0U;
    return static_cast<std::uint32_t>((remaining_us + 999999LL) / 1000000LL);
}

bool TimerModel::running() const { return running_; }
bool TimerModel::paused() const { return paused_; }
bool TimerModel::active() const { return running_ || paused_; }
bool TimerModel::alarm_active() const { return alarm_active_; }

}  // namespace spark::app
