#pragma once

#include <cstddef>
#include <cstdint>

#include "ui/canvas.h"
#include "ui/ui_types.h"

namespace spark::ui::screens {

void draw_header(Canvas& canvas, const HeaderModel& header);
void draw_page_base(Canvas& canvas, const HeaderModel& header);
void draw_data_status(Canvas& canvas, const char* status);
inline constexpr std::uint8_t kRootPageCount = 6U;
void format_root_page_indicator(
    char* output,
    std::size_t output_size,
    std::uint8_t page_number);
void draw_root_page_indicator(Canvas& canvas, std::uint8_t page_number);
void draw_root_page_heading(
    Canvas& canvas,
    const char* title,
    std::uint8_t page_number);
uint16_t subject_color(SubjectColor color);
void draw_menu(Canvas& canvas, const HeaderModel& header, const MenuModel& menu);

}  // namespace spark::ui::screens
