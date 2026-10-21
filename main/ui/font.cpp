#include "ui/font.h"

#include "ui/assets/ui_font_data.h"
#include "ui/assets/ui_font_cjk18_data.h"

namespace spark::ui {
namespace {

const FontGlyph* find_base_glyph(
    uint32_t codepoint,
    int pixel_size,
    FontWeight weight)
{
    const auto bold = static_cast<uint8_t>(weight);
    for (std::size_t index = 0; index < assets::kFontGlyphCount; ++index) {
        const auto& glyph = assets::kFontGlyphs[index];
        if (glyph.codepoint == codepoint &&
            glyph.pixel_size == pixel_size &&
            glyph.bold == bold) {
            return &glyph;
        }
    }
    return nullptr;
}

const FontGlyph* find_cjk18_glyph(uint32_t codepoint)
{
    std::size_t low = 0U;
    std::size_t high = assets::kCjk18GlyphCount;
    while (low < high) {
        const std::size_t middle = low + (high - low) / 2U;
        const auto& glyph = assets::kCjk18Glyphs[middle];
        if (glyph.codepoint < codepoint) {
            low = middle + 1U;
        } else {
            high = middle;
        }
    }
    return low < assets::kCjk18GlyphCount &&
               assets::kCjk18Glyphs[low].codepoint == codepoint
        ? &assets::kCjk18Glyphs[low]
        : nullptr;
}

}  // namespace

const FontGlyph* find_glyph(uint32_t codepoint, int pixel_size, FontWeight weight)
{
    if (pixel_size == 18) {
        // Dynamic backend text is mixed Chinese/Latin. Prefer the full CJK18
        // asset, then fall back to the complete printable ASCII subset from
        // the original UI font. Bold dynamic ASCII may safely use regular 18.
        if (const FontGlyph* cjk = find_cjk18_glyph(codepoint)) return cjk;
        if (const FontGlyph* base = find_base_glyph(codepoint, pixel_size, weight)) {
            return base;
        }
        if (codepoint >= 0x20U && codepoint <= 0x7EU &&
            weight != FontWeight::kRegular) {
            return find_base_glyph(codepoint, pixel_size, FontWeight::kRegular);
        }
        return nullptr;
    }
    return find_base_glyph(codepoint, pixel_size, weight);
}

uint8_t glyph_alpha(const FontGlyph& glyph, int x, int y)
{
    if (x < 0 || x >= glyph.width || y < 0 || y >= glyph.height) {
        return 0;
    }
    const std::size_t pixel_index = static_cast<std::size_t>(y * glyph.width + x);
    const auto address = reinterpret_cast<std::uintptr_t>(&glyph);
    const auto cjk_begin = reinterpret_cast<std::uintptr_t>(assets::kCjk18Glyphs);
    const auto cjk_end = cjk_begin + sizeof(FontGlyph) * assets::kCjk18GlyphCount;
    const uint8_t* bitmap = address >= cjk_begin && address < cjk_end
        ? assets::kCjk18Bitmap
        : assets::kFontBitmap;
    const uint8_t packed = bitmap[glyph.bitmap_offset + pixel_index / 2U];
    return (pixel_index & 1U) == 0U ? static_cast<uint8_t>(packed >> 4U)
                                    : static_cast<uint8_t>(packed & 0x0FU);
}

uint32_t decode_utf8(const char*& cursor)
{
    const auto first = static_cast<uint8_t>(*cursor++);
    if ((first & 0x80U) == 0U) {
        return first;
    }
    if ((first & 0xE0U) == 0xC0U) {
        const auto second = static_cast<uint8_t>(*cursor++);
        return ((first & 0x1FU) << 6U) | (second & 0x3FU);
    }
    if ((first & 0xF0U) == 0xE0U) {
        const auto second = static_cast<uint8_t>(*cursor++);
        const auto third = static_cast<uint8_t>(*cursor++);
        return ((first & 0x0FU) << 12U) |
               ((second & 0x3FU) << 6U) |
               (third & 0x3FU);
    }
    if ((first & 0xF8U) == 0xF0U) {
        const auto second = static_cast<uint8_t>(*cursor++);
        const auto third = static_cast<uint8_t>(*cursor++);
        const auto fourth = static_cast<uint8_t>(*cursor++);
        return ((first & 0x07U) << 18U) |
               ((second & 0x3FU) << 12U) |
               ((third & 0x3FU) << 6U) |
               (fourth & 0x3FU);
    }
    return 0xFFFDU;
}

}  // namespace spark::ui
