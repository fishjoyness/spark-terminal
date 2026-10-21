#pragma once

#include <cstdint>

namespace spark::app {

inline constexpr std::uint16_t kDefaultTimerMinutes = 15U;
inline constexpr std::uint16_t kMinimumTimerMinutes = 1U;
inline constexpr std::uint16_t kMaximumTimerMinutes = 180U;

std::uint16_t sanitize_timer_minutes(std::uint32_t minutes, bool value_present = true);

class TimerModel {
public:
    void configure_last_minutes(std::uint32_t minutes, bool value_present = true);
    void begin_setting();
    bool adjust_minutes(int detents);
    bool start(std::int64_t now_us);
    bool pause(std::int64_t now_us);
    bool resume(std::int64_t now_us);
    bool restore_running(
        std::uint16_t duration_minutes,
        std::uint32_t remaining_seconds,
        std::int64_t now_us);
    bool restore_paused(
        std::uint16_t duration_minutes,
        std::uint32_t remaining_seconds);
    bool restore_ringing(std::uint16_t duration_minutes);
    void cancel();
    bool update(std::int64_t now_us);
    void dismiss_alarm();

    std::uint16_t last_minutes() const;
    std::uint16_t selected_minutes() const;
    std::uint16_t duration_minutes() const;
    std::int64_t end_us() const;
    std::int64_t paused_remaining_us() const;
    std::uint32_t remaining_seconds(std::int64_t now_us) const;
    bool running() const;
    bool paused() const;
    bool active() const;
    bool alarm_active() const;

private:
    std::uint16_t last_minutes_ = kDefaultTimerMinutes;
    std::uint16_t selected_minutes_ = kDefaultTimerMinutes;
    std::uint16_t duration_minutes_ = kDefaultTimerMinutes;
    std::int64_t end_us_ = 0;
    std::int64_t paused_remaining_us_ = 0;
    bool running_ = false;
    bool paused_ = false;
    bool alarm_active_ = false;
};

}  // namespace spark::app
