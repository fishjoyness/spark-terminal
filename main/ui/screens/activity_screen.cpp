#include "ui/screens/screens.h"

#include "ui/screens/common.h"
#include "ui/ui_theme.h"

namespace spark::ui::screens {

void draw_subject_menu(
    Canvas& canvas,
    const HeaderModel& header,
    const MenuItem* items,
    std::size_t item_count,
    std::size_t selected_index)
{
    draw_menu(canvas, header, {"选择科目", items, item_count, selected_index});
}

void draw_activity_menu(
    Canvas& canvas,
    const HeaderModel& header,
    const char* subject_name,
    const MenuItem* items,
    std::size_t item_count,
    std::size_t selected_index)
{
    draw_menu(
        canvas,
        header,
        {subject_name, items, item_count, selected_index % item_count});
}

void draw_ready_to_start(
    Canvas& canvas,
    const HeaderModel& header,
    const char* focus_label,
    SubjectColor color)
{
    draw_page_base(canvas, header);
    canvas.fill_rounded_rect({16, 74, 4, 104}, 2, subject_color(color));
    canvas.draw_text_center(160, 98, "准备开始", 18, colors::kSecondaryText);
    canvas.draw_text_center(
        160, 145, focus_label, 31, colors::kPrimaryText, FontWeight::kBold);
}

}  // namespace spark::ui::screens
