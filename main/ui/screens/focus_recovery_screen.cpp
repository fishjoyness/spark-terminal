#include "ui/screens/screens.h"

#include "ui/ui_theme.h"

namespace spark::ui::screens {

void draw_focus_recovery(Canvas& canvas, const char* activity, const char* elapsed)
{
    canvas.clear(colors::kBackground);
    canvas.draw_text_center(160, 42, "检测到未完成学习任务", 20, colors::kDanger);
    constexpr Rect dialog{22, 66, 276, 142};
    canvas.fill_rounded_rect(dialog, 8, colors::kSurface);
    canvas.stroke_rounded_rect(dialog, 8, 2, colors::kDivider);
    canvas.draw_text_center(160, 100, activity == nullptr ? "学习任务" : activity,
                            22, colors::kPrimaryText);
    canvas.draw_text_center(160, 136, elapsed == nullptr ? "00:00" : elapsed,
                            28, colors::kPrimaryText);
    canvas.draw_text_center(160, 178, "绿键恢复  红键结束", 18, colors::kSecondaryText);
}

}  // namespace spark::ui::screens
