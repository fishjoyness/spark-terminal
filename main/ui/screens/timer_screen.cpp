#include "ui/screens/screens.h"

#include <cstdio>

#include "ui/screens/common.h"
#include "ui/ui_theme.h"

namespace spark::ui::screens {
namespace {

void format_remaining(char* output, std::size_t size, std::uint32_t seconds)
{
    if (seconds >= 3600U) {
        std::snprintf(
            output,
            size,
            "%02lu:%02lu:%02lu",
            static_cast<unsigned long>(seconds / 3600U),
            static_cast<unsigned long>((seconds / 60U) % 60U),
            static_cast<unsigned long>(seconds % 60U));
    } else {
        std::snprintf(
            output,
            size,
            "%02lu:%02lu",
            static_cast<unsigned long>(seconds / 60U),
            static_cast<unsigned long>(seconds % 60U));
    }
}

void draw_timer_title(Canvas& canvas, const char* title, const char* position)
{
    canvas.draw_text(20, 72, title, 18, colors::kPrimaryText, FontWeight::kBold);
    if (position != nullptr) {
        canvas.draw_text_right(300, 71, position, 14, colors::kSecondaryText);
    }
}

void draw_minutes(Canvas& canvas, std::uint16_t minutes)
{
    char value[8]{};
    std::snprintf(value, sizeof(value), "%u", static_cast<unsigned>(minutes));
    canvas.draw_text_center(160, 145, value, 65, colors::kPrimaryText);
    canvas.draw_text_center(160, 173, "分钟", 18, colors::kSecondaryText);
}

}  // namespace

void draw_timer_countdown(Canvas& canvas, std::uint32_t remaining_seconds)
{
    canvas.fill_rect(kTimerCountdownRect, colors::kBackground);
    char remaining[16]{};
    format_remaining(remaining, sizeof(remaining), remaining_seconds);
    canvas.draw_text_center(160, 145, remaining, 38, colors::kPrimaryText);
    canvas.draw_text_center(160, 170, "计时中", 18, colors::kPositive);
}

void draw_timer_root(
    Canvas& canvas,
    const HeaderModel& header,
    std::uint16_t duration_minutes,
    bool running,
    bool paused,
    std::uint32_t remaining_seconds)
{
    draw_page_base(canvas, header);
    draw_root_page_heading(canvas, "快速计时", 4U);
    if (running || paused) {
        char remaining[16]{};
        format_remaining(remaining, sizeof(remaining), remaining_seconds);
        canvas.draw_text_center(160, 145, remaining, 38, colors::kPrimaryText);
        canvas.draw_text_center(
            160, 170, paused ? "已暂停" : "计时中", 18,
            paused ? colors::kWarning : colors::kPositive);
        canvas.draw_text_center(
            160, 206, paused ? "按旋钮继续" : "按旋钮暂停",
            18, colors::kSecondaryText);
        canvas.draw_text_center(160, 228, "红键取消", 18, colors::kSecondaryText);
    } else {
        draw_minutes(canvas, duration_minutes);
        canvas.draw_text_center(160, 218, "按旋钮设置倒计时", 18, colors::kSecondaryText);
    }
}

void draw_timer_set(
    Canvas& canvas,
    const HeaderModel& header,
    std::uint16_t selected_minutes)
{
    draw_page_base(canvas, header);
    draw_timer_title(canvas, "设置倒计时", nullptr);
    draw_minutes(canvas, selected_minutes);
    canvas.draw_text_center(160, 205, "旋转调节 · 每格 1 分钟", 18, colors::kSecondaryText);
    canvas.draw_text_center(160, 228, "绿键开始 · 红键返回", 18, colors::kSecondaryText);
}

void draw_timer_detail(
    Canvas& canvas,
    const HeaderModel& header,
    std::uint32_t remaining_seconds)
{
    draw_page_base(canvas, header);
    draw_timer_title(canvas, "剩余时间", nullptr);
    draw_timer_countdown(canvas, remaining_seconds);
    canvas.draw_text_center(160, 218, "红键取消计时 · 按旋钮返回", 18, colors::kSecondaryText);
}

void draw_timer_cancel_confirm(
    Canvas& canvas,
    const HeaderModel& header,
    std::uint32_t remaining_seconds)
{
    draw_page_base(canvas, header);
    draw_timer_title(canvas, "确认取消计时？", nullptr);
    char remaining[16]{};
    format_remaining(remaining, sizeof(remaining), remaining_seconds);
    canvas.draw_text_center(160, 142, remaining, 38, colors::kPrimaryText);
    canvas.draw_text_center(160, 193, "绿键确认取消", 18, colors::kWarning);
    canvas.draw_text_center(160, 220, "红键返回", 18, colors::kSecondaryText);
}

void draw_timer_alarm(
    Canvas& canvas,
    const HeaderModel& header,
    std::uint16_t duration_minutes)
{
    draw_page_base(canvas, header);
    canvas.draw_text_center(160, 102, "时间到了", 18, colors::kWarning, FontWeight::kBold);
    char duration[24]{};
    std::snprintf(
        duration,
        sizeof(duration),
        "%u 分钟",
        static_cast<unsigned>(duration_minutes));
    canvas.draw_text_center(160, 153, duration, 18, colors::kPrimaryText, FontWeight::kBold);
    canvas.draw_text_center(160, 216, "按绿色、红色或旋钮停止提醒", 18, colors::kSecondaryText);
}

}  // namespace spark::ui::screens
