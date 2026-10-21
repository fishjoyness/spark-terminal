#pragma once

#include <cstdint>

namespace spark::app {

struct WeeklyStatsValues {
    std::uint32_t completed_focus_seconds = 0U;
    std::uint32_t completed_count = 0U;
    std::uint8_t elapsed_natural_days = 0U;
};

// Device JSON numbers arrive as doubles through cJSON. Accept only finite,
// non-negative integers and an ISO weekday count in [1, 7].
bool validate_weekly_stats(
    double completed_focus_seconds,
    double completed_count,
    double elapsed_natural_days,
    WeeklyStatsValues& output);

std::uint32_t weekly_daily_average_seconds(const WeeklyStatsValues& values);

}  // namespace spark::app
