#include "ui/screens/screens.h"

#include <algorithm>

#include "ui/font.h"
#include "ui/screens/common.h"
#include "ui/text_viewport.h"
#include "ui/ui_theme.h"
#include "ui/voice_animation.h"

namespace spark::ui::screens {
namespace {

void draw_microphone(Canvas& canvas, int center_y, uint16_t color)
{
    canvas.fill_rounded_rect({151, center_y - 22, 18, 32}, 9, color);
    canvas.stroke_rounded_rect({143, center_y - 15, 34, 34}, 15, 2, color);
    canvas.fill_rect({158, center_y + 17, 3, 11}, color);
    canvas.fill_rect({150, center_y + 27, 19, 2}, color);
}

void draw_voice_orb(Canvas& canvas, int center_y, int radius, uint16_t color)
{
    canvas.fill_circle(160, center_y, radius, colors::kSurface);
    canvas.stroke_circle(160, center_y, radius, 2, color);
    canvas.stroke_circle(160, center_y, radius - 6, 1, colors::kDivider);
    draw_microphone(canvas, center_y, color);
}

void draw_wave(Canvas& canvas, int center_y, uint16_t color, uint32_t animation_ms)
{
    constexpr int kBaseHeights[] = {6, 11, 17, 11, 6};
    const int phase = static_cast<int>((animation_ms / 100U) % 5U);
    for (int index = 0; index < 5; ++index) {
        const int distance = std::abs(index - phase);
        const int height = kBaseHeights[index] + (distance == 0 ? 4 : 0);
        canvas.fill_rounded_rect(
            {250 + index * 10, center_y - height / 2, 4, height}, 2, color);
    }
}

void draw_processing(Canvas& canvas, uint16_t color, uint32_t animation_ms)
{
    constexpr int kX[] = {136, 152, 168, 184};
    const int active = static_cast<int>(sending_dot_index(animation_ms));
    const int pulse = static_cast<int>((animation_ms / 120U) % 6U);
    canvas.stroke_circle(160, 114, 18 + (pulse > 3 ? 6 - pulse : pulse), 2, color);
    for (int index = 0; index < 4; ++index) {
        canvas.fill_circle(kX[index], 146, index == active ? 6 : 3, color);
    }
}

void draw_response_text(
    Canvas& canvas,
    const char* text,
    std::size_t visible_codepoints,
    std::size_t top_line)
{
    if (text == nullptr || *text == '\0') {
        canvas.draw_text_center(160, 151, "回答内容准备中", 18, colors::kSecondaryText);
        return;
    }

    constexpr int kBaselineOffset = 17;

    const std::size_t line_count = count_visual_lines(
        text, visible_codepoints, kVoiceResponseTextWidth, kVoiceResponseTextSize);
    const std::size_t start_line = clamp_text_viewport_top_line(
        top_line, line_count, kVoiceResponseVisibleLineCount);
    TextLayoutCursor cursor = begin_text_layout(
        text, visible_codepoints, kVoiceResponseTextWidth, kVoiceResponseTextSize);
    TextVisualLine line{};
    std::size_t line_index = 0U;
    std::size_t drawn = 0U;
    while (drawn < kVoiceResponseVisibleLineCount && next_visual_line(&cursor, &line)) {
        if (line_index++ < start_line) continue;
        canvas.draw_text_range(
            kVoiceResponseTextX,
            kVoiceResponseViewportRect.y + kBaselineOffset +
                static_cast<int>(drawn) * kVoiceResponseLineHeight,
            line.text,
            line.byte_length,
            kVoiceResponseTextSize,
            colors::kPrimaryText);
        ++drawn;
    }
}

}  // namespace

void draw_voice_listening_timer(Canvas& canvas, const char* elapsed)
{
    canvas.fill_rect(kVoiceTimerRect, colors::kBackground);
    canvas.draw_text_center(
        160,
        158,
        elapsed != nullptr ? elapsed : "00:00",
        30,
        colors::kPrimaryText);
}

void draw_voice_listening_activity(
    Canvas& canvas,
    const char* elapsed,
    std::uint8_t audio_level,
    std::uint32_t animation_ms)
{
    canvas.fill_rect(kVoiceListeningDynamicRect, colors::kBackground);
    for (std::size_t index = 0; index < 9U; ++index) {
        const int height = voice_bar_height(audio_level, index, animation_ms);
        canvas.fill_rounded_rect(
            {67 + static_cast<int>(index) * 23, 151 - height / 2, 7, height},
            3,
            colors::kSelection);
    }
    canvas.draw_text_center(
        160,
        190,
        elapsed != nullptr ? elapsed : "00:00",
        24,
        colors::kPrimaryText);
}

void draw_voice_sending_animation(Canvas& canvas, std::uint32_t animation_ms)
{
    canvas.fill_rect(kVoiceSendingAnimationRect, colors::kBackground);
    draw_processing(canvas, colors::kSelection, animation_ms);
}

void draw_voice_speaking_animation(Canvas& canvas, std::uint32_t animation_ms)
{
    canvas.fill_rect(kVoiceSpeakingAnimationRect, colors::kBackground);
    draw_wave(canvas, 62, colors::kPositive, animation_ms);
}

void draw_voice_response_viewport(Canvas& canvas, const VoicePageModel& model)
{
    canvas.fill_rect(kVoiceResponseViewportRect, colors::kBackground);
    draw_response_text(
        canvas,
        model.response_text,
        model.visible_codepoints,
        model.response_top_line);
}

void draw_voice_page(Canvas& canvas, const VoicePageModel& model)
{
    if (model.header.date_and_weekday != nullptr && model.header.time != nullptr) {
        draw_page_base(canvas, model.header);
    } else {
        canvas.clear(colors::kBackground);
    }

    if (model.state == VoiceState::kListening) {
        canvas.draw_text(20, 70, "正在听你说…", 22, colors::kPrimaryText, FontWeight::kBold);
        draw_voice_orb(canvas, 101, 29, colors::kSelection);
        draw_voice_listening_activity(
            canvas,
            model.metric_text,
            model.audio_level,
            model.animation_ms);
        canvas.draw_text_center(
            160, 220, "再次按绿键提交 · 红键取消", 18, colors::kSecondaryText);
        return;
    }

    if (model.state == VoiceState::kRecorded) {
        canvas.fill_circle(160, 60, 24, colors::kPositive);
        canvas.draw_line(148, 60, 157, 69, colors::kBackground);
        canvas.draw_line(157, 69, 174, 50, colors::kBackground);
        canvas.draw_text_center(160, 112, "RECORDED", 26, colors::kPrimaryText);
        canvas.draw_text_center(
            160, 151,
            model.metric_text != nullptr ? model.metric_text : "0.0 sec",
            28, colors::kPrimaryText);
        canvas.draw_text_center(
            160, 182,
            model.detail_text != nullptr ? model.detail_text : "0 KB",
            16, colors::kSecondaryText);
        canvas.draw_text_center(
            160, 214,
            model.footer_text != nullptr ? model.footer_text : "LOCAL ONLY",
            15, colors::kWarning);
        return;
    }

    if (model.state == VoiceState::kCaptureError) {
        canvas.stroke_circle(160, 69, 24, 3, colors::kDanger);
        canvas.draw_line(146, 55, 174, 83, colors::kDanger);
        canvas.draw_line(174, 55, 146, 83, colors::kDanger);
        canvas.draw_text_center(160, 130, "VOICE ERROR", 25, colors::kPrimaryText);
        canvas.draw_text_center(
            160,
            174,
            model.detail_text != nullptr ? model.detail_text : "NETWORK",
            16,
            colors::kDanger);
        canvas.draw_text_center(160, 211, "RETURNING HOME", 14, colors::kSecondaryText);
        return;
    }

    if (model.state == VoiceState::kFreeQuotaExhausted) {
        canvas.clear(colors::kBackground);
        canvas.draw_text_center(160, 120, "免费额度已用完", 24, colors::kDanger);
        return;
    }

    if (model.state == VoiceState::kResult) {
        canvas.draw_text(20, 70, "Spark AI", 22, colors::kPrimaryText, FontWeight::kBold);
        canvas.fill_rect({24, 79, 272, 1}, colors::kDivider);
        draw_voice_response_viewport(canvas, model);
        return;
    }

    uint16_t accent = colors::kSelection;
    const char* title = "聆听中";
    const char* subtitle = "15 秒内说完";

    switch (model.state) {
        case VoiceState::kListening:
        case VoiceState::kRecorded:
        case VoiceState::kCaptureError:
        case VoiceState::kFreeQuotaExhausted:
        case VoiceState::kResult:
            return;
        case VoiceState::kProcessing:
            title = "正在思考…";
            subtitle = "请稍候";
            draw_voice_sending_animation(canvas, model.animation_ms);
            break;
        case VoiceState::kSpeaking:
            accent = colors::kPositive;
            canvas.draw_text(20, 70, "正在回答", 22, colors::kPrimaryText, FontWeight::kBold);
            draw_voice_speaking_animation(canvas, model.animation_ms);
            canvas.fill_rect({24, 79, 272, 1}, colors::kDivider);
            draw_voice_response_viewport(canvas, model);
            return;
        case VoiceState::kLocalOnly:
            accent = colors::kWarning;
            title = "当前只支持本地命令";
            subtitle = "网络语音暂不可用";
            canvas.stroke_circle(160, 83, 23, 3, accent);
            canvas.draw_line(145, 68, 175, 98, accent);
            canvas.draw_line(175, 68, 145, 98, accent);
            break;
        case VoiceState::kError:
            accent = colors::kDanger;
            title = "AI 暂不可用";
            subtitle = "已返回本地模式";
            canvas.stroke_circle(160, 83, 23, 3, accent);
            canvas.draw_line(145, 68, 175, 98, accent);
            canvas.draw_line(175, 68, 145, 98, accent);
            break;
    }

    const int title_size =
        (model.state == VoiceState::kLocalOnly || model.state == VoiceState::kError) ? 18 : 22;
    if (model.state == VoiceState::kProcessing) {
        canvas.draw_text(20, 70, "Spark AI", 22, colors::kPrimaryText, FontWeight::kBold);
        canvas.draw_text_center(160, 190, title, title_size, colors::kPrimaryText);
        canvas.draw_text_center(160, 218, subtitle, 18, accent);
    } else {
        canvas.draw_text_center(160, 151, title, title_size, colors::kPrimaryText);
        canvas.draw_text_center(160, 190, subtitle, 18, accent);
    }
}

}  // namespace spark::ui::screens
