#include "ui/screens/screens.h"

#include <algorithm>
#include <cstring>

#include "ui/schedule_layout.h"
#include "ui/screens/common.h"
#include "ui/text_viewport.h"
#include "ui/ui_theme.h"

namespace spark::ui::screens {
namespace {

void draw_task_lines(
    Canvas& canvas,
    const ScheduleItem& item,
    int row_top,
    int clip_top,
    int clip_bottom)
{
    const char* const text =
        item.title != nullptr && item.title[0] != '\0' ? item.title : "暂无";
    TextLayoutCursor cursor = begin_text_layout(
        text,
        count_utf8_codepoints(text),
        kScheduleTaskWidth,
        kScheduleTaskTextSize);
    TextVisualLine line{};
    std::size_t line_index = 0U;
    while (next_visual_line(&cursor, &line)) {
        const int baseline = row_top + kScheduleRowPaddingTop + 17 +
            static_cast<int>(line_index) * kScheduleLineHeight;
        const int glyph_top = baseline - 17;
        if (glyph_top >= clip_top && baseline + 3 < clip_bottom && line.byte_length > 0U) {
            canvas.draw_text_range(
                kScheduleTaskX,
                baseline,
                line.text,
                line.byte_length,
                kScheduleTaskTextSize,
                std::strcmp(text, "暂无") == 0
                    ? colors::kSecondaryText
                    : colors::kPrimaryText);
        }
        ++line_index;
    }
}

void draw_schedule_row(
    Canvas& canvas,
    int row_top,
    const ScheduleItem& item,
    bool current,
    int clip_top,
    int clip_bottom)
{
    const int row_height = schedule_row_height(item);
    const int visible_top = std::max(row_top, clip_top);
    const int visible_bottom = std::min(row_top + row_height, clip_bottom);
    if (visible_top >= visible_bottom) return;

    if (current) {
        canvas.fill_rect(
            {kScheduleContentLeft, visible_top, 3, visible_bottom - visible_top},
            colors::kSelection);
    }
    canvas.fill_rect(
        {kScheduleSeparatorX, visible_top, 1, visible_bottom - visible_top},
        colors::kDivider);

    const int time_baseline = row_top + kScheduleRowPaddingTop + 17;
    if (time_baseline - 17 >= clip_top && time_baseline + 3 < clip_bottom) {
        canvas.draw_text(
            kScheduleTimeX,
            time_baseline,
            item.time != nullptr ? item.time : "--:-----:--",
            kScheduleTimeTextSize,
            current ? colors::kSelection : colors::kSecondaryText);
    }
    draw_task_lines(canvas, item, row_top, clip_top, clip_bottom);

    const int divider_y = row_top + row_height + kScheduleRowGap / 2;
    if (divider_y >= clip_top && divider_y < clip_bottom) {
        canvas.fill_rect(
            {kScheduleContentLeft, divider_y,
             kScheduleContentRight - kScheduleContentLeft, 1},
            colors::kDivider);
    }
}

}  // namespace

void draw_schedule(
    Canvas& canvas,
    const HeaderModel& header,
    const ScheduleItem* items,
    std::size_t item_count,
    std::size_t current_index,
    const char* data_status)
{
    draw_page_base(canvas, header);
    draw_data_status(canvas, data_status);
    draw_root_page_heading(canvas, "今日日程", 2U);
    if (items == nullptr || item_count == 0U) {
        canvas.draw_text_center(160, 145, "暂无", 18, colors::kSecondaryText);
        return;
    }

    const std::size_t start = std::min(current_index, item_count - 1U);
    const std::size_t visible = schedule_overview_whole_item_count(
        items, item_count, start);
    if (visible == 0U) {
        canvas.draw_text_center(160, 137, "当前任务较长", 18, colors::kPrimaryText);
        canvas.draw_text_center(160, 169, "按下旋钮查看完整日程", 15, colors::kSecondaryText);
        return;
    }

    int top = kScheduleViewportTop;
    for (std::size_t offset = 0U; offset < visible; ++offset) {
        const std::size_t index = start + offset;
        draw_schedule_row(
            canvas,
            top,
            items[index],
            index == current_index,
            kScheduleViewportTop,
            kScheduleViewportBottom);
        top += schedule_row_height(items[index]) + kScheduleRowGap;
    }
}

void draw_schedule_day(
    Canvas& canvas,
    const HeaderModel& header,
    const ScheduleItem* items,
    std::size_t item_count,
    std::size_t current_index,
    int scroll_px,
    const char* data_status)
{
    draw_page_base(canvas, header);
    draw_data_status(canvas, data_status);
    canvas.draw_text(20, 69, "全天日程", 20, colors::kPrimaryText, FontWeight::kBold);
    if (items == nullptr || item_count == 0U) {
        canvas.draw_text_center(160, 145, "暂无", 18, colors::kSecondaryText);
        return;
    }

    int content_top = kScheduleViewportTop -
        std::clamp(scroll_px, 0, schedule_max_scroll_px(items, item_count));
    for (std::size_t index = 0U; index < item_count; ++index) {
        draw_schedule_row(
            canvas,
            content_top,
            items[index],
            index == current_index,
            kScheduleViewportTop,
            kScheduleViewportBottom);
        content_top += schedule_row_height(items[index]) + kScheduleRowGap;
        if (content_top >= kScheduleViewportBottom) break;
    }
}

}  // namespace spark::ui::screens
