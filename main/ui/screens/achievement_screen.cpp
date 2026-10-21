#include "ui/screens/screens.h"

#include <cstdio>

#include "ui/screens/common.h"
#include "ui/weekly_summary.h"
#include "ui/ui_theme.h"

namespace spark::ui::screens {

void draw_achievement(Canvas& canvas, const DemoModel& model)
{
    draw_page_base(canvas, model.header);
    draw_data_status(canvas, model.data_status);
    draw_root_page_heading(canvas, "今日成就", 3U);
    canvas.draw_text_center(
        160, 145, model.achievement.total_duration, 37, colors::kPositive, FontWeight::kBold);
    canvas.fill_rect({32, 170, 256, 1}, colors::kDivider);

    if (model.achievement.streak_days != nullptr &&
        model.achievement.streak_days[0] != '\0') {
        canvas.draw_text_center(82, 197, "完成次数", 14, colors::kSecondaryText);
        canvas.draw_text_center(
            82, 224, model.achievement.completed_count, 20, colors::kPrimaryText);
        canvas.draw_text_center(238, 197, "连续专注", 14, colors::kSecondaryText);
        canvas.draw_text_center(
            238, 224, model.achievement.streak_days, 20, colors::kPrimaryText);
    } else {
        canvas.draw_text_center(160, 197, "完成次数", 14, colors::kSecondaryText);
        canvas.draw_text_center(
            160, 224, model.achievement.completed_count, 20, colors::kPrimaryText);
    }
}

void draw_weekly_summary(
    Canvas& canvas,
    const HeaderModel& header,
    const WeeklySummaryModel& weekly,
    const char* data_status)
{
    draw_page_base(canvas, header);
    draw_data_status(canvas, data_status);
    canvas.draw_text(20, 72, "本周总结", 18, colors::kPrimaryText, FontWeight::kBold);

    char total_focus[40]{};
    char completion_count[20]{};
    char daily_average[40]{};
    if (weekly.available && weekly.elapsed_natural_days > 0U) {
        format_duration_zh(
            weekly.total_focus_seconds, total_focus, sizeof(total_focus));
        std::snprintf(
            completion_count,
            sizeof(completion_count),
            "%lu次",
            static_cast<unsigned long>(weekly.completion_count));
        format_duration_zh(
            weekly.total_focus_seconds / weekly.elapsed_natural_days,
            daily_average,
            sizeof(daily_average));
    } else {
        std::snprintf(total_focus, sizeof(total_focus), "暂无数据");
        std::snprintf(completion_count, sizeof(completion_count), "暂无数据");
        std::snprintf(daily_average, sizeof(daily_average), "暂无数据");
        canvas.draw_text_right(300, 94, "暂无本周数据", 18, colors::kWarning);
    }

    struct MetricRow {
        const char* label;
        const char* value;
        int baseline;
    };
    const MetricRow rows[]{
        {"总专注时间", total_focus, 120},
        {"完成次数", completion_count, 161},
        {"日均专注", daily_average, 202},
    };
    for (const auto& row : rows) {
        canvas.draw_text(20, row.baseline, row.label, 18, colors::kSecondaryText);
        canvas.draw_text_right(
            300, row.baseline, row.value, 18,
            weekly.available ? colors::kPrimaryText : colors::kSecondaryText,
            FontWeight::kBold);
    }
    canvas.fill_rect({20, 132, 280, 1}, colors::kDivider);
    canvas.fill_rect({20, 173, 280, 1}, colors::kDivider);
    canvas.draw_text_right(300, 229, "红键返回", 18, colors::kSecondaryText);
}

}  // namespace spark::ui::screens
