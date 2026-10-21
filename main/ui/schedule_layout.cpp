#include "ui/schedule_layout.h"

#include <algorithm>

#include "ui/text_viewport.h"

namespace spark::ui {

std::size_t schedule_task_visual_lines(const ScheduleItem& item)
{
    const char* const text =
        item.title != nullptr && item.title[0] != '\0' ? item.title : "暂无";
    return std::max<std::size_t>(
        1U,
        count_visual_lines(
            text,
            count_utf8_codepoints(text),
            kScheduleTaskWidth,
            kScheduleTaskTextSize));
}

int schedule_row_height(const ScheduleItem& item)
{
    const int text_height = static_cast<int>(schedule_task_visual_lines(item)) *
        kScheduleLineHeight;
    return std::max(
        kScheduleMinimumRowHeight,
        kScheduleRowPaddingTop + text_height + kScheduleRowPaddingBottom);
}

int schedule_row_top(const ScheduleItem* items, std::size_t item_count, std::size_t index)
{
    if (items == nullptr || item_count == 0U) return 0;
    const std::size_t end = std::min(index, item_count);
    int top = 0;
    for (std::size_t row = 0U; row < end; ++row) {
        top += schedule_row_height(items[row]) + kScheduleRowGap;
    }
    return top;
}

int schedule_content_height(const ScheduleItem* items, std::size_t item_count)
{
    if (items == nullptr || item_count == 0U) return 0;
    return schedule_row_top(items, item_count, item_count) - kScheduleRowGap;
}

int schedule_max_scroll_px(const ScheduleItem* items, std::size_t item_count)
{
    return std::max(0, schedule_content_height(items, item_count) - kScheduleViewportHeight);
}

int schedule_initial_scroll_px(
    const ScheduleItem* items,
    std::size_t item_count,
    std::size_t current_index)
{
    if (items == nullptr || item_count == 0U) return 0;
    return std::min(
        schedule_row_top(items, item_count, std::min(current_index, item_count - 1U)),
        schedule_max_scroll_px(items, item_count));
}

std::size_t schedule_overview_whole_item_count(
    const ScheduleItem* items,
    std::size_t item_count,
    std::size_t start_index)
{
    if (items == nullptr || start_index >= item_count) return 0U;
    int used = 0;
    std::size_t count = 0U;
    for (std::size_t index = start_index; index < item_count; ++index) {
        const int required = schedule_row_height(items[index]) +
            (count == 0U ? 0 : kScheduleRowGap);
        if (used + required > kScheduleViewportHeight) break;
        used += required;
        ++count;
    }
    return count;
}

}  // namespace spark::ui
