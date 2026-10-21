#pragma once

#include <cstddef>

#include "ui/ui_types.h"

namespace spark::ui {

inline constexpr int kScheduleContentLeft = 20;
inline constexpr int kScheduleContentRight = 300;
inline constexpr int kScheduleSeparatorX = 122;
inline constexpr int kScheduleTimeColumnWidth =
    kScheduleSeparatorX - kScheduleContentLeft;
inline constexpr int kScheduleTimeX = kScheduleContentLeft + 8;
inline constexpr int kScheduleTimeTextSize = 16;
inline constexpr int kScheduleTaskX = 136;
inline constexpr int kScheduleTaskWidth = kScheduleContentRight - kScheduleTaskX;
inline constexpr int kScheduleViewportTop = 78;
inline constexpr int kScheduleViewportBottom = 228;
inline constexpr int kScheduleViewportHeight =
    kScheduleViewportBottom - kScheduleViewportTop;
inline constexpr int kScheduleTaskTextSize = 18;
inline constexpr int kScheduleLineHeight = 22;
inline constexpr int kScheduleRowPaddingTop = 7;
inline constexpr int kScheduleRowPaddingBottom = 7;
inline constexpr int kScheduleMinimumRowHeight = 38;
inline constexpr int kScheduleRowGap = 4;

std::size_t schedule_task_visual_lines(const ScheduleItem& item);
int schedule_row_height(const ScheduleItem& item);
int schedule_row_top(const ScheduleItem* items, std::size_t item_count, std::size_t index);
int schedule_content_height(const ScheduleItem* items, std::size_t item_count);
int schedule_max_scroll_px(const ScheduleItem* items, std::size_t item_count);
int schedule_initial_scroll_px(
    const ScheduleItem* items,
    std::size_t item_count,
    std::size_t current_index);
std::size_t schedule_overview_whole_item_count(
    const ScheduleItem* items,
    std::size_t item_count,
    std::size_t start_index);

}  // namespace spark::ui
