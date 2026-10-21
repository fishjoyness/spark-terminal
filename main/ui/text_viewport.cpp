#include "ui/text_viewport.h"

#include <algorithm>

namespace spark::ui {
namespace {

int glyph_advance(std::uint32_t codepoint, int pixel_size, FontWeight weight)
{
    const FontGlyph* glyph = find_glyph(codepoint, pixel_size, weight);
    if (glyph == nullptr) {
        glyph = find_glyph(0x25A1U, pixel_size, FontWeight::kRegular);
    }
    if (glyph == nullptr) {
        glyph = find_glyph(' ', pixel_size, FontWeight::kRegular);
    }
    return glyph != nullptr ? glyph->advance : 0;
}

bool can_wrap_after(std::uint32_t codepoint)
{
    // CJK is naturally breakable between characters. Latin words remain
    // intact when possible and fall back to a codepoint-safe hard wrap only
    // when a single token is wider than the viewport.
    return codepoint == ' ' || codepoint == '\t' || codepoint == '-' ||
           codepoint == '/' || codepoint == ',' || codepoint == '.' ||
           codepoint == ':' || codepoint == ';' ||
           (codepoint >= 0x2E80U && codepoint <= 0x9FFFU) ||
           (codepoint >= 0x3000U && codepoint <= 0x303FU) ||
           (codepoint >= 0xFF00U && codepoint <= 0xFFEFU);
}

}  // namespace

TextLayoutCursor begin_text_layout(
    const char* text,
    std::size_t maximum_codepoints,
    int maximum_width,
    int pixel_size,
    FontWeight weight)
{
    return {
        text,
        maximum_codepoints,
        std::max(1, maximum_width),
        pixel_size,
        weight,
    };
}

bool next_visual_line(TextLayoutCursor* layout, TextVisualLine* line)
{
    if (layout == nullptr || line == nullptr || layout->cursor == nullptr ||
        *layout->cursor == '\0' || layout->remaining_codepoints == 0U) {
        return false;
    }

    const char* const line_start = layout->cursor;
    const char* scan = line_start;
    std::size_t consumed = 0U;
    int width = 0;
    const char* last_wrap = nullptr;
    std::size_t consumed_at_wrap = 0U;
    int width_at_wrap = 0;

    while (*scan != '\0' && consumed < layout->remaining_codepoints) {
        const char* const character_start = scan;
        const std::uint32_t codepoint = decode_utf8(scan);
        if (codepoint == '\n') {
            line->text = line_start;
            line->byte_length = static_cast<std::size_t>(character_start - line_start);
            line->pixel_width = width;
            layout->cursor = scan;
            layout->remaining_codepoints -= consumed + 1U;
            return true;
        }

        const int advance = glyph_advance(
            codepoint, layout->pixel_size, layout->weight);
        if (consumed > 0U && width + advance > layout->maximum_width) {
            if (last_wrap != nullptr) {
                line->text = line_start;
                line->byte_length = static_cast<std::size_t>(last_wrap - line_start);
                line->pixel_width = width_at_wrap;
                layout->cursor = last_wrap;
                layout->remaining_codepoints -= consumed_at_wrap;
                return true;
            }
            line->text = line_start;
            line->byte_length = static_cast<std::size_t>(character_start - line_start);
            line->pixel_width = width;
            layout->cursor = character_start;
            layout->remaining_codepoints -= consumed;
            return true;
        }

        width += advance;
        ++consumed;
        if (can_wrap_after(codepoint)) {
            last_wrap = scan;
            consumed_at_wrap = consumed;
            width_at_wrap = width;
        }
        if (width >= layout->maximum_width) break;
    }

    line->text = line_start;
    line->byte_length = static_cast<std::size_t>(scan - line_start);
    line->pixel_width = width;
    layout->cursor = scan;
    layout->remaining_codepoints -= consumed;
    return true;
}

std::size_t count_utf8_codepoints(const char* text)
{
    if (text == nullptr) return 0U;
    std::size_t count = 0U;
    const char* cursor = text;
    while (*cursor != '\0') {
        decode_utf8(cursor);
        ++count;
    }
    return count;
}

std::size_t utf8_prefix_bytes(const char* text, std::size_t maximum_codepoints)
{
    if (text == nullptr || maximum_codepoints == 0U) return 0U;
    const char* cursor = text;
    std::size_t consumed = 0U;
    while (*cursor != '\0' && consumed < maximum_codepoints) {
        decode_utf8(cursor);
        ++consumed;
    }
    return static_cast<std::size_t>(cursor - text);
}

std::size_t playback_visible_codepoints(
    std::size_t total_codepoints,
    std::uint32_t elapsed_ms,
    std::uint32_t playback_duration_ms)
{
    if (total_codepoints == 0U) return 0U;
    if (playback_duration_ms == 0U || elapsed_ms >= playback_duration_ms) {
        return total_codepoints;
    }
    // A small visual lead keeps the lightweight subtitle reveal from visibly
    // trailing natural Chinese speech. Playback completion still performs an
    // explicit force-complete handoff; this is not timing synchronization.
    const std::uint64_t led_elapsed =
        static_cast<std::uint64_t>(elapsed_ms) * 115U / 100U +
        static_cast<std::uint64_t>(playback_duration_ms) * 5U / 100U;
    const std::uint64_t clamped_elapsed = std::min<std::uint64_t>(
        led_elapsed, playback_duration_ms);
    const std::size_t visible = static_cast<std::size_t>(
        (static_cast<std::uint64_t>(total_codepoints) * clamped_elapsed) /
        playback_duration_ms);
    return std::max<std::size_t>(1U, visible);
}

std::size_t count_visual_lines(
    const char* text,
    std::size_t maximum_codepoints,
    int maximum_width,
    int pixel_size,
    FontWeight weight)
{
    TextLayoutCursor cursor = begin_text_layout(
        text, maximum_codepoints, maximum_width, pixel_size, weight);
    TextVisualLine line{};
    std::size_t count = 0U;
    while (next_visual_line(&cursor, &line)) ++count;
    return count;
}

std::size_t text_viewport_max_scroll(
    std::size_t line_count,
    std::size_t visible_line_count)
{
    return visible_line_count > 0U && line_count > visible_line_count
        ? line_count - visible_line_count
        : 0U;
}

std::size_t clamp_text_viewport_top_line(
    std::size_t top_line,
    std::size_t line_count,
    std::size_t visible_line_count)
{
    return std::min(top_line, text_viewport_max_scroll(line_count, visible_line_count));
}

}  // namespace spark::ui
