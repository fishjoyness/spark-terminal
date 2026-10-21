#include "app/weekly_stats.h"

#include <cmath>
#include <limits>

namespace spark::app {
namespace {

bool is_uint32_value(double value)
{
    return std::isfinite(value) && value >= 0.0 &&
           value <= static_cast<double>(std::numeric_limits<std::uint32_t>::max()) &&
           std::floor(value) == value;
}

}  // namespace

bool validate_weekly_stats(
    double completed_focus_seconds,
    double completed_count,
    double elapsed_natural_days,
    WeeklyStatsValues& output)
{
    output = {};
    if (!is_uint32_value(completed_focus_seconds) ||
        !is_uint32_value(completed_count) ||
        !std::isfinite(elapsed_natural_days) ||
        elapsed_natural_days < 1.0 || elapsed_natural_days > 7.0 ||
        std::floor(elapsed_natural_days) != elapsed_natural_days) {
        return false;
    }
    output.completed_focus_seconds =
        static_cast<std::uint32_t>(completed_focus_seconds);
    output.completed_count = static_cast<std::uint32_t>(completed_count);
    output.elapsed_natural_days = static_cast<std::uint8_t>(elapsed_natural_days);
    return true;
}

std::uint32_t weekly_daily_average_seconds(const WeeklyStatsValues& values)
{
    return values.elapsed_natural_days == 0U
        ? 0U
        : values.completed_focus_seconds / values.elapsed_natural_days;
}

}  // namespace spark::app
