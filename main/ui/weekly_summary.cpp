#include "ui/weekly_summary.h"

#include <cstdio>

namespace spark::ui {

void format_duration_zh(
    std::uint32_t duration_seconds,
    char* output,
    std::size_t output_size)
{
    if (output == nullptr || output_size == 0U) return;
    const std::uint32_t total_minutes = duration_seconds / 60U;
    if (total_minutes < 60U) {
        std::snprintf(
            output,
            output_size,
            "%lu分钟",
            static_cast<unsigned long>(total_minutes));
        return;
    }

    const std::uint32_t hours = total_minutes / 60U;
    const std::uint32_t minutes = total_minutes % 60U;
    if (minutes == 0U) {
        std::snprintf(
            output,
            output_size,
            "%lu小时",
            static_cast<unsigned long>(hours));
    } else {
        std::snprintf(
            output,
            output_size,
            "%lu小时%lu分钟",
            static_cast<unsigned long>(hours),
            static_cast<unsigned long>(minutes));
    }
}

}  // namespace spark::ui
