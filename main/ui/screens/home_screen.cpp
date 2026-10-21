#include "ui/screens/screens.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>

#ifdef ESP_PLATFORM
#include "esp_log.h"
#endif

#include "ui/screens/common.h"
#include "ui/text_viewport.h"
#include "ui/ui_theme.h"

namespace spark::ui::screens {

HomeTimeBounds home_time_bounds(const Canvas& canvas, const char* time_text)
{
    const char* text = time_text != nullptr ? time_text : "";
    const int width = canvas.text_width(
        text, kHomeCurrentTimeTextSize, kHomeCurrentTimeFontWeight);
    int top = std::numeric_limits<int>::max();
    int bottom = std::numeric_limits<int>::min();
    const char* cursor = text;
    while (*cursor != '\0') {
        const std::uint32_t codepoint = decode_utf8(cursor);
        const FontGlyph* glyph = find_glyph(
            codepoint, kHomeCurrentTimeTextSize, kHomeCurrentTimeFontWeight);
        if (glyph == nullptr) {
            continue;
        }
        top = std::min(top, kHomeCurrentTimeBaselineY + glyph->y_offset);
        bottom = std::max(
            bottom,
            kHomeCurrentTimeBaselineY + glyph->y_offset + glyph->height);
    }
    if (top == std::numeric_limits<int>::max()) {
        top = kHomeCurrentTimeBaselineY;
        bottom = kHomeCurrentTimeBaselineY;
    }
    return {(kScreenWidth - width) / 2, top, width, bottom - top};
}

const char* home_current_slot_text(const PlanModel& current_plan)
{
    const bool has_task = current_plan.title != nullptr &&
        current_plan.title[0] != '\0' &&
        std::strcmp(current_plan.title, "暂无") != 0 &&
        std::strcmp(current_plan.title, "暂无安排") != 0;
    return has_task ? current_plan.title : "暂无";
}

void draw_home(
    Canvas& canvas,
    const HeaderModel& header,
    const PlanModel& current_plan,
    const FocusModel& focus,
    bool focus_running,
    const char* data_status)
{
    (void)data_status;
    canvas.clear(colors::kBackground);
    canvas.draw_text(
        16, 28,
        header.date_and_weekday != nullptr ? header.date_and_weekday : "--/--  周-",
        16, colors::kSecondaryText);
    if (header.battery_text != nullptr && header.battery_text[0] != '\0') {
        canvas.draw_text_right(
            250, 28, header.battery_text, 16,
            header.battery_low ? colors::kDanger : colors::kSecondaryText);
    }
    canvas.draw_text_right(304, 28, "1/6", 16, colors::kSecondaryText);
    canvas.fill_rect({0, 40, kScreenWidth, 1}, colors::kDivider);

    const char* time_text = header.time != nullptr ? header.time : "--:--";
    const HomeTimeBounds time_bounds = home_time_bounds(canvas, time_text);
#ifdef ESP_PLATFORM
    int hour = -1;
    int minute = -1;
    std::sscanf(time_text, "%d:%d", &hour, &minute);
    ESP_LOGI(
        "SparkHome",
        "HOME_TIME_RENDER timeText=%s hour=%d minute=%d font=%d x=%d y=%d width=%d height=%d",
        time_text, hour, minute, kHomeCurrentTimeTextSize,
        time_bounds.x, time_bounds.y, time_bounds.width, time_bounds.height);
    ESP_LOGI(
        "SparkHome",
        "HOME_TIME_BOUNDS x=%d y=%d w=%d h=%d clipX=0 clipY=41 clipW=320 clipH=92",
        time_bounds.x, time_bounds.y, time_bounds.width, time_bounds.height);
#endif
    canvas.draw_text(
        time_bounds.x, kHomeCurrentTimeBaselineY, time_text,
        kHomeCurrentTimeTextSize, colors::kPrimaryText,
        kHomeCurrentTimeFontWeight);
    if (focus_running) {
        char active[96]{};
        std::snprintf(active, sizeof(active), "%s",
                      focus.activity != nullptr ? focus.activity : "");
        canvas.draw_text_center(160, 158, "专注中", 17, colors::kPositive);
        canvas.draw_text_center(160, 188, active, 18, colors::kPrimaryText);
        canvas.draw_text_center(
            160, 222,
            focus.elapsed != nullptr ? focus.elapsed : "00:00",
            kHomeFocusElapsedTextSize, colors::kSelection,
            kHomeFocusElapsedFontWeight);
    } else {
        const char* slot =
            current_plan.time_range != nullptr && current_plan.time_range[0] != '\0'
                ? current_plan.time_range
                : "--:--";
        const char* task = home_current_slot_text(current_plan);
        const bool has_task = std::strcmp(task, "暂无") != 0;
        const int slot_width = canvas.text_width(
            slot, kHomeBodyTextSize, FontWeight::kBold);
        const int task_maximum_width = std::max(
            1,
            std::min(
                kHomeSlotTaskMaximumWidth,
                kScreenWidth - 20 - slot_width - kHomeSlotTaskGap));
        TextLayoutCursor cursor = begin_text_layout(
            task, count_utf8_codepoints(task), task_maximum_width,
            kHomeBodyTextSize);
        TextVisualLine line{};
        const bool has_line = next_visual_line(&cursor, &line);
        const int task_width = has_line
            ? canvas.text_width_range(
                  line.text, line.byte_length, kHomeBodyTextSize)
            : 0;
        const int group_width = slot_width + kHomeSlotTaskGap + task_width;
        const int slot_x = std::max(10, (kScreenWidth - group_width) / 2);
        const int task_x = slot_x + slot_width + kHomeSlotTaskGap;
#ifdef ESP_PLATFORM
        ESP_LOGI(
            "SparkHome",
            "HOME_SLOT_RENDER slot=%s hasTask=%s text=\"%s\" bytes=%u codepoints=%u x=%d y=%d maxWidth=%d clipW=%d",
            slot,
            has_task ? "true" : "false",
            task,
            static_cast<unsigned>(std::strlen(task)),
            static_cast<unsigned>(count_utf8_codepoints(task)),
            task_x,
            kHomeSlotBaselineY,
            task_maximum_width,
            kScreenWidth - task_x);
#endif
        canvas.draw_text(
            slot_x, kHomeSlotBaselineY, slot,
            kHomeBodyTextSize, colors::kSelection, FontWeight::kBold);
        if (has_line) {
            canvas.draw_text_range(
                task_x, kHomeSlotBaselineY,
                line.text, line.byte_length, kHomeBodyTextSize,
                has_task ? colors::kPrimaryText : colors::kSecondaryText);
        }
    }
}

void draw_home_focus_elapsed(Canvas& canvas, const char* elapsed)
{
    canvas.fill_rect(kHomeFocusElapsedRect, colors::kBackground);
    canvas.draw_text_center(
        160, 222, elapsed != nullptr ? elapsed : "00:00",
        kHomeFocusElapsedTextSize, colors::kSelection,
        kHomeFocusElapsedFontWeight);
}

void draw_voice_home(Canvas& canvas, const HeaderModel& header, const char* data_status)
{
    draw_page_base(canvas, header);
    draw_data_status(canvas, data_status);
    draw_root_page_heading(canvas, "Spark AI", 6U);

    canvas.fill_rounded_rect({154, 96, 12, 22}, 6, colors::kSelection);
    canvas.stroke_rounded_rect({148, 103, 24, 24}, 11, 2, colors::kSelection);
    canvas.fill_rect({159, 126, 3, 9}, colors::kSelection);
    canvas.fill_rect({152, 134, 17, 2}, colors::kSelection);

    canvas.draw_text_center(160, 171, "你好，我在。", 18, colors::kPrimaryText);
    canvas.draw_text_center(160, 199, "按下旋钮开始说话", 18, colors::kPrimaryText);
}

}  // namespace spark::ui::screens
