#include "ui/screens/screens.h"

#include "ui/screens/common.h"
#include "ui/ui_theme.h"

namespace spark::ui::screens {

void draw_complete_confirm(Canvas& canvas, const DemoModel& model)
{
    draw_page_base(canvas, model.completed_header);
    constexpr Rect dialog{28, 68, 264, 140};
    canvas.fill_rounded_rect(dialog, 8, colors::kSurface);
    canvas.stroke_rounded_rect(dialog, 8, 2, colors::kDanger);
    canvas.draw_text_center(160, 106, "完成本次专注？", 24, colors::kDanger);
    canvas.draw_text_center(160, 150, model.focus.activity, 22, colors::kPrimaryText);
    canvas.draw_text_center(160, 189, model.focus.elapsed, 28, colors::kPrimaryText);
}

}  // namespace spark::ui::screens
