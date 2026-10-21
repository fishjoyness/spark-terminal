#include "ui/canvas.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace spark::ui {

Canvas::Canvas(uint8_t* pixels, int width, int height)
    : pixels_(pixels), width_(width), height_(height)
{
}

void Canvas::clear(uint16_t color)
{
    fill_rect({0, 0, width_, height_}, color);
}

void Canvas::put_pixel(int x, int y, uint16_t color)
{
    if (x < 0 || x >= width_ || y < 0 || y >= height_) {
        return;
    }
    const auto offset = static_cast<std::size_t>((y * width_ + x) * 2);
    pixels_[offset] = static_cast<uint8_t>(color >> 8U);
    pixels_[offset + 1U] = static_cast<uint8_t>(color & 0xFFU);
}

uint16_t Canvas::pixel(int x, int y) const
{
    if (x < 0 || x >= width_ || y < 0 || y >= height_) {
        return 0;
    }
    const auto offset = static_cast<std::size_t>((y * width_ + x) * 2);
    return static_cast<uint16_t>((pixels_[offset] << 8U) | pixels_[offset + 1U]);
}

void Canvas::blend_pixel(int x, int y, uint16_t color, uint8_t alpha_4bit)
{
    if (alpha_4bit == 0U) {
        return;
    }
    if (alpha_4bit >= 15U) {
        put_pixel(x, y, color);
        return;
    }

    const uint16_t background = pixel(x, y);
    const int alpha = alpha_4bit;
    const int inverse = 15 - alpha;

    const int foreground_red = ((color >> 11U) & 0x1FU) * 255 / 31;
    const int foreground_green = ((color >> 5U) & 0x3FU) * 255 / 63;
    const int foreground_blue = (color & 0x1FU) * 255 / 31;
    const int background_red = ((background >> 11U) & 0x1FU) * 255 / 31;
    const int background_green = ((background >> 5U) & 0x3FU) * 255 / 63;
    const int background_blue = (background & 0x1FU) * 255 / 31;

    put_pixel(
        x,
        y,
        rgb565(
            static_cast<uint8_t>((foreground_red * alpha + background_red * inverse) / 15),
            static_cast<uint8_t>((foreground_green * alpha + background_green * inverse) / 15),
            static_cast<uint8_t>((foreground_blue * alpha + background_blue * inverse) / 15)));
}

void Canvas::fill_rect(Rect rect, uint16_t color)
{
    const int left = std::max(0, rect.x);
    const int top = std::max(0, rect.y);
    const int right = std::min(width_, rect.x + rect.width);
    const int bottom = std::min(height_, rect.y + rect.height);
    for (int y = top; y < bottom; ++y) {
        for (int x = left; x < right; ++x) {
            put_pixel(x, y, color);
        }
    }
}

bool Canvas::inside_rounded_rect(int x, int y, Rect rect, int radius) const
{
    if (x < rect.x || x >= rect.x + rect.width || y < rect.y || y >= rect.y + rect.height) {
        return false;
    }
    if (radius <= 0) {
        return true;
    }
    const int left = rect.x + radius;
    const int right = rect.x + rect.width - radius - 1;
    const int top = rect.y + radius;
    const int bottom = rect.y + rect.height - radius - 1;
    if ((x >= left && x <= right) || (y >= top && y <= bottom)) {
        return true;
    }
    const int center_x = x < left ? left : right;
    const int center_y = y < top ? top : bottom;
    const int dx = x - center_x;
    const int dy = y - center_y;
    return dx * dx + dy * dy <= radius * radius;
}

void Canvas::fill_rounded_rect(Rect rect, int radius, uint16_t color)
{
    for (int y = rect.y; y < rect.y + rect.height; ++y) {
        for (int x = rect.x; x < rect.x + rect.width; ++x) {
            if (inside_rounded_rect(x, y, rect, radius)) {
                put_pixel(x, y, color);
            }
        }
    }
}

void Canvas::stroke_rounded_rect(Rect rect, int radius, int thickness, uint16_t color)
{
    const Rect inner{rect.x + thickness, rect.y + thickness,
                     rect.width - thickness * 2, rect.height - thickness * 2};
    const int inner_radius = std::max(0, radius - thickness);
    for (int y = rect.y; y < rect.y + rect.height; ++y) {
        for (int x = rect.x; x < rect.x + rect.width; ++x) {
            if (inside_rounded_rect(x, y, rect, radius) &&
                !inside_rounded_rect(x, y, inner, inner_radius)) {
                put_pixel(x, y, color);
            }
        }
    }
}

void Canvas::draw_line(int x0, int y0, int x1, int y1, uint16_t color)
{
    const int dx = std::abs(x1 - x0);
    const int sx = x0 < x1 ? 1 : -1;
    const int dy = -std::abs(y1 - y0);
    const int sy = y0 < y1 ? 1 : -1;
    int error = dx + dy;
    while (true) {
        put_pixel(x0, y0, color);
        if (x0 == x1 && y0 == y1) {
            break;
        }
        const int doubled = error * 2;
        if (doubled >= dy) {
            error += dy;
            x0 += sx;
        }
        if (doubled <= dx) {
            error += dx;
            y0 += sy;
        }
    }
}

void Canvas::fill_circle(int center_x, int center_y, int radius, uint16_t color)
{
    for (int y = -radius; y <= radius; ++y) {
        for (int x = -radius; x <= radius; ++x) {
            if (x * x + y * y <= radius * radius) {
                put_pixel(center_x + x, center_y + y, color);
            }
        }
    }
}

void Canvas::stroke_circle(int center_x, int center_y, int radius, int thickness, uint16_t color)
{
    const int outer_squared = radius * radius;
    const int inner_radius = std::max(0, radius - thickness);
    const int inner_squared = inner_radius * inner_radius;
    for (int y = -radius; y <= radius; ++y) {
        for (int x = -radius; x <= radius; ++x) {
            const int distance = x * x + y * y;
            if (distance <= outer_squared && distance >= inner_squared) {
                put_pixel(center_x + x, center_y + y, color);
            }
        }
    }
}

int Canvas::text_width(const char* text, int pixel_size, FontWeight weight) const
{
    return text_width_range(text, std::strlen(text), pixel_size, weight);
}

int Canvas::text_width_range(
    const char* text,
    std::size_t byte_length,
    int pixel_size,
    FontWeight weight) const
{
    int width = 0;
    const char* cursor = text;
    const char* const end = text + byte_length;
    while (cursor < end && *cursor != '\0') {
        const uint32_t codepoint = decode_utf8(cursor);
        const FontGlyph* glyph = find_glyph(codepoint, pixel_size, weight);
        if (glyph == nullptr) {
            glyph = find_glyph(0x25A1U, pixel_size, FontWeight::kRegular);
        }
        if (glyph == nullptr) {
            glyph = find_glyph(' ', pixel_size, weight);
        }
        if (glyph != nullptr) {
            width += glyph->advance;
        }
    }
    return width;
}

void Canvas::draw_text(int x, int baseline_y, const char* text, int pixel_size, uint16_t color,
                       FontWeight weight)
{
    draw_text_range(x, baseline_y, text, std::strlen(text), pixel_size, color, weight);
}

void Canvas::draw_text_range(
    int x,
    int baseline_y,
    const char* text,
    std::size_t byte_length,
    int pixel_size,
    uint16_t color,
    FontWeight weight)
{
    int cursor_x = x;
    const char* cursor = text;
    const char* const end = text + byte_length;
    while (cursor < end && *cursor != '\0') {
        const uint32_t codepoint = decode_utf8(cursor);
        const FontGlyph* glyph = find_glyph(codepoint, pixel_size, weight);
        if (glyph == nullptr) {
            glyph = find_glyph(0x25A1U, pixel_size, FontWeight::kRegular);
        }
        if (glyph == nullptr) {
            glyph = find_glyph(' ', pixel_size, weight);
        }
        if (glyph == nullptr) {
            continue;
        }
        for (int y = 0; y < glyph->height; ++y) {
            for (int glyph_x = 0; glyph_x < glyph->width; ++glyph_x) {
                blend_pixel(
                    cursor_x + glyph->x_offset + glyph_x,
                    baseline_y + glyph->y_offset + y,
                    color,
                    glyph_alpha(*glyph, glyph_x, y));
            }
        }
        cursor_x += glyph->advance;
    }
}

void Canvas::draw_text_right(int right_x, int baseline_y, const char* text, int pixel_size,
                             uint16_t color, FontWeight weight)
{
    draw_text(right_x - text_width(text, pixel_size, weight), baseline_y, text, pixel_size, color, weight);
}

void Canvas::draw_text_center(int center_x, int baseline_y, const char* text, int pixel_size,
                              uint16_t color, FontWeight weight)
{
    draw_text(center_x - text_width(text, pixel_size, weight) / 2,
              baseline_y, text, pixel_size, color, weight);
}

void Canvas::draw_rgb565_image(int x, int y, int width, int height, const uint8_t* image)
{
    for (int image_y = 0; image_y < height; ++image_y) {
        for (int image_x = 0; image_x < width; ++image_x) {
            const std::size_t offset = static_cast<std::size_t>((image_y * width + image_x) * 2);
            put_pixel(x + image_x, y + image_y,
                      static_cast<uint16_t>((image[offset] << 8U) | image[offset + 1U]));
        }
    }
}

}  // namespace spark::ui
