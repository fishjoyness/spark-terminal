#pragma once

namespace spark::power {

inline constexpr bool kDeepSleepEnabled = true;
inline constexpr bool kTimerDeepSleepEnabled = true;
// Keep Alarm RTC wake disabled until REAL_HARDWARE_ALARM_WAKE passes.
inline constexpr bool kAlarmDeepSleepEnabled = false;

}  // namespace spark::power
