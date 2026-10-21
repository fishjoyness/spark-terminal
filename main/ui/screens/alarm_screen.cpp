#include "ui/screens/screens.h"

#include <algorithm>
#include <array>
#include <cstdio>

#include "ui/screens/common.h"
#include "ui/ui_theme.h"

namespace spark::ui::screens {
namespace {

void format_alarm_time(char* output, std::size_t size, const app::AlarmEntry& alarm)
{
    std::snprintf(output, size, "%02u:%02u",
                  static_cast<unsigned>(alarm.hour),
                  static_cast<unsigned>(alarm.minute));
}

void draw_subpage_title(Canvas& canvas, const char* title, const char* position = nullptr)
{
    canvas.draw_text(20, 70, title, 22, colors::kPrimaryText, FontWeight::kBold);
    if (position != nullptr) {
        canvas.draw_text_right(300, 70, position, 14, colors::kSecondaryText);
    }
}

const char* next_day_label(std::uint8_t day_offset, const app::AlarmNow& now)
{
    if (day_offset == 0U) return "今天";
    if (day_offset == 1U) return "明天";
    constexpr const char* days[] = {
        "周一", "周二", "周三", "周四", "周五", "周六", "周日",
    };
    return days[(now.weekday + day_offset) % 7U];
}

void draw_time_selector(
    Canvas& canvas,
    const app::AlarmEntry& draft,
    std::uint8_t selected_part)
{
    char time[8]{};
    format_alarm_time(time, sizeof(time), draft);
    canvas.draw_text_center(160, 132, time, 38, colors::kPrimaryText);
    if (selected_part == 0U) {
        canvas.fill_rounded_rect({104, 141, 45, 3}, 1, colors::kSelection);
    } else if (selected_part == 1U) {
        canvas.fill_rounded_rect({171, 141, 45, 3}, 1, colors::kSelection);
    }
}

void draw_edit_row(
    Canvas& canvas,
    int baseline,
    const char* label,
    const char* value,
    bool selected,
    bool editing = false)
{
    const int top = baseline - 24;
    if (selected) {
        canvas.fill_rounded_rect({14, top, 292, 30}, 6, colors::kSurface);
        canvas.fill_rounded_rect({14, top, 3, 30}, 1, colors::kSelection);
    }
    canvas.draw_text(
        26, baseline, label, 18,
        selected ? colors::kPrimaryText : colors::kSecondaryText);
    canvas.draw_text_right(
        294, baseline, value, 18,
        editing ? colors::kSelection :
            (selected ? colors::kPrimaryText : colors::kSecondaryText));
}

}  // namespace

void draw_alarm_root(
    Canvas& canvas,
    const HeaderModel& header,
    const app::AlarmModel& alarms,
    const app::AlarmNow& now)
{
    draw_page_base(canvas, header);
    draw_root_page_heading(canvas, "闹钟", 5U);

    if (alarms.count() == 0U) {
        canvas.draw_text_center(160, 145, "暂无闹钟", 18, colors::kSecondaryText);
        canvas.draw_text_center(
            160, 218, "按旋钮查看 / 新建", 18, colors::kSecondaryText);
        return;
    }

    app::AlarmOccurrence next{};
    if (!alarms.next_enabled(now, next)) {
        char count[24]{};
        std::snprintf(count, sizeof(count), "共 %u 个闹钟",
                      static_cast<unsigned>(alarms.count()));
        canvas.draw_text_center(160, 137, "暂无已开启闹钟", 18, colors::kSecondaryText);
        canvas.draw_text_center(160, 174, count, 18, colors::kPrimaryText);
        canvas.draw_text_center(160, 218, "按旋钮查看全部", 18, colors::kSecondaryText);
        return;
    }

    const app::AlarmEntry& alarm = alarms.at(next.index);
    char time[8]{};
    char status[40]{};
    char count[24]{};
    format_alarm_time(time, sizeof(time), alarm);
    std::snprintf(status, sizeof(status), "%s · 已开启",
                  next_day_label(next.day_offset, now));
    std::snprintf(count, sizeof(count), "共 %u 个闹钟",
                  static_cast<unsigned>(alarms.count()));
    canvas.draw_text_center(160, 133, time, 38, colors::kPrimaryText);
    canvas.draw_text_center(160, 165, status, 18, colors::kPositive);
    canvas.draw_text_center(160, 194, count, 18, colors::kPrimaryText);
    canvas.draw_text_center(160, 224, "按旋钮查看全部", 18, colors::kSecondaryText);
}

void draw_alarm_list(
    Canvas& canvas,
    const HeaderModel& header,
    const app::AlarmModel& alarms,
    const app::AlarmNow& now,
    std::size_t selected_index)
{
    draw_page_base(canvas, header);
    char position[16]{};
    if (alarms.count() != 0U) {
        std::snprintf(position, sizeof(position), "%u/%u",
                      static_cast<unsigned>(std::min(selected_index, alarms.count() - 1U) + 1U),
                      static_cast<unsigned>(alarms.count()));
    }
    draw_subpage_title(canvas, "闹钟列表", position[0] == '\0' ? nullptr : position);

    if (alarms.count() == 0U) {
        canvas.draw_text_center(160, 145, "暂无闹钟", 18, colors::kSecondaryText);
        canvas.draw_text_center(160, 228, "绿键 新建 · 红键 返回", 18, colors::kSecondaryText);
        return;
    }

    std::array<std::size_t, app::kMaximumAlarms> order{};
    const std::size_t count = alarms.sorted_indices(now, order);
    const std::size_t selected = std::min(selected_index, count - 1U);
    constexpr std::size_t kVisibleRows = 3U;
    std::size_t first = 0U;
    if (count > kVisibleRows) {
        if (selected + 1U >= count) first = count - kVisibleRows;
        else if (selected > 0U) first = selected - 1U;
    }

    for (std::size_t row = 0U; row < kVisibleRows && first + row < count; ++row) {
        const std::size_t ordinal = first + row;
        const app::AlarmEntry& alarm = alarms.at(order[ordinal]);
        const int top = 82 + static_cast<int>(row) * 44;
        const int baseline = top + 28;
        const bool active = ordinal == selected;
        if (active) {
            canvas.fill_rounded_rect({14, top, 292, 40}, 6, colors::kSurface);
            canvas.stroke_rounded_rect({14, top, 292, 40}, 6, 1, colors::kSelection);
            canvas.fill_rounded_rect({14, top, 3, 40}, 1, colors::kSelection);
        }
        char time[8]{};
        format_alarm_time(time, sizeof(time), alarm);
        canvas.draw_text(26, baseline, time, 20,
                         active ? colors::kPrimaryText : colors::kSecondaryText);
        canvas.draw_text(132, baseline, app::alarm_repeat_summary(alarm), 18,
                         active ? colors::kPrimaryText : colors::kSecondaryText);
        canvas.draw_text_right(
            294, baseline, alarm.enabled ? "开" : "关", 18,
            alarm.enabled ? colors::kPositive : colors::kSecondaryText);
    }
    canvas.draw_text_center(160, 228, "绿键 新建 · 红键 返回", 18, colors::kSecondaryText);
}

void draw_alarm_create(
    Canvas& canvas,
    const HeaderModel& header,
    const app::AlarmEntry& draft,
    std::uint8_t editor_field)
{
    draw_page_base(canvas, header);
    draw_subpage_title(canvas, "新建闹钟");
    draw_time_selector(canvas, draft, editor_field);
    canvas.draw_text_center(
        160, 178, app::alarm_repeat_summary(draft), 18,
        editor_field == 2U ? colors::kSelection : colors::kSecondaryText);
    const char* hint = editor_field == 0U ? "旋转设置小时 · 按旋钮继续" :
        (editor_field == 1U ? "旋转设置分钟 · 按旋钮继续" : "旋转选择重复方式");
    canvas.draw_text_center(160, 204, hint, 18, colors::kSecondaryText);
    canvas.draw_text_center(160, 228, "绿键 保存 · 红键 取消", 18, colors::kSecondaryText);
}

void draw_alarm_edit(
    Canvas& canvas,
    const HeaderModel& header,
    const app::AlarmEntry& draft,
    std::uint8_t editor_field,
    std::uint8_t editor_value_field)
{
    draw_page_base(canvas, header);
    draw_subpage_title(canvas, "编辑闹钟");
    char time[8]{};
    format_alarm_time(time, sizeof(time), draft);
    draw_edit_row(canvas, 101, "时间", time, editor_field == 0U,
                  editor_value_field == 0U || editor_value_field == 1U);
    draw_edit_row(canvas, 133, "重复", app::alarm_repeat_summary(draft),
                  editor_field == 1U, editor_value_field == 2U);
    draw_edit_row(canvas, 165, "状态", draft.enabled ? "开启" : "关闭",
                  editor_field == 2U);
    draw_edit_row(canvas, 197, "删除闹钟", "按下选择", editor_field == 3U);
    canvas.draw_text_center(160, 228, "绿键 保存 · 红键 返回", 18, colors::kSecondaryText);
}

void draw_alarm_delete_confirm(
    Canvas& canvas,
    const HeaderModel& header,
    const app::AlarmEntry& alarm)
{
    draw_page_base(canvas, header);
    draw_subpage_title(canvas, "确认删除？");
    char time[8]{};
    format_alarm_time(time, sizeof(time), alarm);
    canvas.draw_text_center(160, 142, time, 38, colors::kPrimaryText);
    canvas.draw_text_center(160, 188, "绿键 确认删除", 18, colors::kWarning);
    canvas.draw_text_center(160, 220, "红键 取消", 18, colors::kSecondaryText);
}

void draw_alarm_ringing(
    Canvas& canvas,
    const HeaderModel& header,
    const app::AlarmEntry& alarm)
{
    draw_page_base(canvas, header);
    char time[8]{};
    format_alarm_time(time, sizeof(time), alarm);
    canvas.draw_text_center(160, 102, "闹钟响了", 22, colors::kWarning, FontWeight::kBold);
    canvas.draw_text_center(160, 158, time, 38, colors::kPrimaryText);
    canvas.draw_text_center(160, 190, alarm.label, 18, colors::kPrimaryText);
    canvas.draw_text_center(160, 228, "按任意键停止", 18, colors::kSecondaryText);
}

}  // namespace spark::ui::screens
