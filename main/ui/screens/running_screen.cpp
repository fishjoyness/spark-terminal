#include "ui/screens/screens.h"

#include "ui/screens/common.h"
#include "ui/ui_theme.h"

namespace spark::ui::screens {

void draw_running_timer(Canvas& canvas, const char* elapsed)
{
    canvas.fill_rect(kRunningTimerRect, colors::kBackground);
    canvas.draw_text_center(162, 193, elapsed, 38, colors::kPositive);
}

void draw_running(Canvas& canvas, const DemoModel& model)
{
    draw_page_base(canvas, model.header);
    canvas.draw_text(16, 82, model.focus.plan.time_range, 17, colors::kSelection);
    canvas.fill_rect({145, 61, 1, 27}, colors::kDivider);
    canvas.draw_text(158, 82, model.focus.plan.title, 18, colors::kPrimaryText);
    canvas.fill_rect({16, 100, 288, 1}, colors::kDivider);
    canvas.fill_rounded_rect(
        {16, 119, 4, 78}, 2, subject_color(model.focus.color));
    canvas.draw_text(36, 146, model.focus.activity, 22, colors::kPrimaryText);
    draw_running_timer(canvas, model.focus.elapsed);
}

}  // namespace spark::ui::screens
