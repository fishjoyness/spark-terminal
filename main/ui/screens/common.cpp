#include "ui/screens/common.h"

#include <algorithm>
#include <cstdio>

#include "ui/ui_theme.h"

namespace spark::ui::screens {

void draw_header(Canvas& canvas, const HeaderModel& header)
{
    canvas.fill_rect({0, 0, kScreenWidth, 41}, colors::kBackground);
    canvas.draw_text(16, 28, header.date_and_weekday, 16, colors::kSecondaryText);
    if (header.battery_text != nullptr && header.battery_text[0] != '\0') {
        canvas.draw_text_right(
            242, 28, header.battery_text, 16,
            header.battery_low ? colors::kDanger : colors::kSecondaryText);
    }
    canvas.draw_text_right(304, 29, header.time, 19, colors::kPrimaryText);
    canvas.fill_rect({0, 40, kScreenWidth, 1}, colors::kDivider);
}

void draw_page_base(Canvas& canvas, const HeaderModel& header)
{
    canvas.clear(colors::kBackground);
    draw_header(canvas, header);
}

void draw_data_status(Canvas& canvas, const char* status)
{
    if (status == nullptr || status[0] == '\0') return;
    canvas.draw_text_right(304, 59, status, 11, colors::kWarning);
}

void format_root_page_indicator(
    char* output,
    std::size_t output_size,
    std::uint8_t page_number)
{
    if (output == nullptr || output_size == 0U) return;
    const unsigned safe_page = std::min<unsigned>(
        std::max<unsigned>(1U, page_number), kRootPageCount);
    std::snprintf(
        output,
        output_size,
        "%u/%u",
        safe_page,
        static_cast<unsigned>(kRootPageCount));
}

void draw_root_page_indicator(Canvas& canvas, std::uint8_t page_number)
{
    char indicator[8]{};
    format_root_page_indicator(indicator, sizeof(indicator), page_number);
    canvas.draw_text_right(300, 71, indicator, 14, colors::kSecondaryText);
}

void draw_root_page_heading(
    Canvas& canvas,
    const char* title,
    std::uint8_t page_number)
{
    canvas.draw_text(
        20, 70, title != nullptr ? title : "",
        22, colors::kPrimaryText, FontWeight::kBold);
    draw_root_page_indicator(canvas, page_number);
}

uint16_t subject_color(SubjectColor color)
{
    switch (color) {
        case SubjectColor::kMath:
            return colors::kMath;
        case SubjectColor::kEnglish:
            return colors::kEnglish;
        case SubjectColor::kCs408:
            return colors::kCs408;
        case SubjectColor::kProject:
            return colors::kProject;
        case SubjectColor::kPolitics:
            return colors::kPolitics;
    }
    return colors::kSelection;
}

void draw_menu(Canvas& canvas, const HeaderModel& header, const MenuModel& menu)
{
    draw_page_base(canvas, header);
    canvas.draw_text(16, 73, menu.title, 22, colors::kPrimaryText, FontWeight::kBold);

    constexpr std::size_t visible_rows = 3;
    std::size_t first = 0;
    if (menu.item_count > visible_rows) {
        if (menu.selected_index == 0) {
            first = 0;
        } else if (menu.selected_index >= menu.item_count - 1) {
            first = menu.item_count - visible_rows;
        } else {
            first = menu.selected_index - 1;
        }
    }

    for (std::size_t row = 0; row < visible_rows && first + row < menu.item_count; ++row) {
        const std::size_t item_index = first + row;
        const int top = 88 + static_cast<int>(row) * 45;
        const int baseline = 117 + static_cast<int>(row) * 45;
        const bool selected = item_index == menu.selected_index;
        if (selected) {
            canvas.fill_rounded_rect({12, top, 296, 44}, 6, colors::kSurface);
            canvas.stroke_rounded_rect({12, top, 296, 44}, 6, 1, colors::kSelection);
            canvas.fill_rounded_rect({12, top, 4, 44}, 2,
                                     subject_color(menu.items[item_index].color));
        }
        canvas.draw_text(
            32,
            baseline,
            menu.items[item_index].label,
            23,
            selected ? colors::kPrimaryText : colors::kSecondaryText);
    }

    char position[16]{};
    const unsigned current = static_cast<unsigned>(menu.selected_index + 1U);
    const unsigned total = static_cast<unsigned>(menu.item_count);
    // The menu size is bounded (5 subjects, at most 4 activities).
    position[0] = static_cast<char>('0' + current);
    position[1] = ' ';
    position[2] = '/';
    position[3] = ' ';
    position[4] = static_cast<char>('0' + total);
    position[5] = '\0';
    canvas.draw_text_right(304, 223, position, 12, colors::kSecondaryText);
}

}  // namespace spark::ui::screens
