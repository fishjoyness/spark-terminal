#pragma once

#include <cstddef>
#include <cstdint>

namespace spark::ui {

enum class FontWeight : uint8_t {
    kRegular = 0,
    kBold = 1,
};

struct FontGlyph {
    uint32_t codepoint;
    uint32_t bitmap_offset;
    uint8_t pixel_size;
    uint8_t bold;
    uint8_t width;
    uint8_t height;
    int8_t x_offset;
    int8_t y_offset;
    uint8_t advance;
};

const FontGlyph* find_glyph(uint32_t codepoint, int pixel_size, FontWeight weight);
uint8_t glyph_alpha(const FontGlyph& glyph, int x, int y);
uint32_t decode_utf8(const char*& cursor);

}  // namespace spark::ui
