#pragma once

#include <cstddef>
#include <cstdint>

#include "ui/font.h"
#include "ui/ui_theme.h"

namespace spark::ui {

class Canvas {
public:
    Canvas(uint8_t* pixels, int width, int height);

    void clear(uint16_t color);
    void put_pixel(int x, int y, uint16_t color);
    uint16_t pixel(int x, int y) const;
    void blend_pixel(int x, int y, uint16_t color, uint8_t alpha_4bit);

    void fill_rect(Rect rect, uint16_t color);
    void fill_rounded_rect(Rect rect, int radius, uint16_t color);
    void stroke_rounded_rect(Rect rect, int radius, int thickness, uint16_t color);
    void draw_line(int x0, int y0, int x1, int y1, uint16_t color);
    void fill_circle(int center_x, int center_y, int radius, uint16_t color);
    void stroke_circle(int center_x, int center_y, int radius, int thickness, uint16_t color);

    int text_width(const char* text, int pixel_size, FontWeight weight = FontWeight::kRegular) const;
    int text_width_range(
        const char* text,
        std::size_t byte_length,
        int pixel_size,
        FontWeight weight = FontWeight::kRegular) const;
    void draw_text(int x, int baseline_y, const char* text, int pixel_size, uint16_t color,
                   FontWeight weight = FontWeight::kRegular);
    void draw_text_range(
        int x,
        int baseline_y,
        const char* text,
        std::size_t byte_length,
        int pixel_size,
        uint16_t color,
        FontWeight weight = FontWeight::kRegular);
    void draw_text_right(int right_x, int baseline_y, const char* text, int pixel_size, uint16_t color,
                         FontWeight weight = FontWeight::kRegular);
    void draw_text_center(int center_x, int baseline_y, const char* text, int pixel_size, uint16_t color,
                          FontWeight weight = FontWeight::kRegular);

    void draw_rgb565_image(int x, int y, int width, int height, const uint8_t* image);

private:
    bool inside_rounded_rect(int x, int y, Rect rect, int radius) const;

    uint8_t* pixels_;
    int width_;
    int height_;
};

}  // namespace spark::ui
