#include "ui/screens/screens.h"

#include "ui/ui_theme.h"

namespace spark::ui::screens {

void draw_ambient(Canvas& canvas, const DemoModel& model)
{
    canvas.clear(colors::kAmbientBackground);
    canvas.draw_text_center(160, 105, model.header.time, 65, colors::kAmbientText);
    canvas.draw_text_center(160, 141, "08月13日　周四", 16, colors::kAmbientSecondary);
    canvas.fill_rect({36, 170, 248, 1}, colors::kAmbientDivider);
    canvas.draw_text(36, 213, model.current_plan.time_range, 18, colors::kAmbientSecondary);
    canvas.draw_text_right(284, 213, model.current_plan.title, 18, rgb565(0xA2, 0xAA, 0xB2));
}

}  // namespace spark::ui::screens
