#pragma once

#include <cstddef>
#include <cstdint>

#include "ui/font.h"

namespace spark::ui {

// A visual line references the original UTF-8 string. No line-sized scratch
// buffer is needed on the ESP32 main task stack.
struct TextVisualLine {
    const char* text = nullptr;
    std::size_t byte_length = 0U;
    int pixel_width = 0;
};

struct TextLayoutCursor {
    const char* cursor = nullptr;
    std::size_t remaining_codepoints = 0U;
    int maximum_width = 0;
    int pixel_size = 18;
    FontWeight weight = FontWeight::kRegular;
};

struct VoiceTextVisibility {
    std::size_t full_bytes = 0U;
    std::size_t full_codepoints = 0U;
    std::size_t visible_bytes = 0U;
    std::size_t visible_codepoints = 0U;

    void reset(std::size_t bytes, std::size_t codepoints)
    {
        full_bytes = bytes;
        full_codepoints = codepoints;
        visible_bytes = 0U;
        visible_codepoints = 0U;
    }

    void force_complete()
    {
        visible_bytes = full_bytes;
        visible_codepoints = full_codepoints;
    }
};

TextLayoutCursor begin_text_layout(
    const char* text,
    std::size_t maximum_codepoints,
    int maximum_width,
    int pixel_size,
    FontWeight weight = FontWeight::kRegular);

bool next_visual_line(TextLayoutCursor* cursor, TextVisualLine* line);

std::size_t count_utf8_codepoints(const char* text);

std::size_t utf8_prefix_bytes(
    const char* text,
    std::size_t maximum_codepoints);

std::size_t playback_visible_codepoints(
    std::size_t total_codepoints,
    std::uint32_t elapsed_ms,
    std::uint32_t playback_duration_ms);

std::size_t count_visual_lines(
    const char* text,
    std::size_t maximum_codepoints,
    int maximum_width,
    int pixel_size,
    FontWeight weight = FontWeight::kRegular);

// scroll_from_bottom=0 follows the newest line. Increasing it moves the
// viewport upward; values beyond the first line are safely clamped.
std::size_t text_viewport_max_scroll(
    std::size_t line_count,
    std::size_t visible_line_count);

std::size_t clamp_text_viewport_top_line(
    std::size_t top_line,
    std::size_t line_count,
    std::size_t visible_line_count);

}  // namespace spark::ui
