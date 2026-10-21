#include "ui/screens/screens.h"

#include <cstdio>

#include "ui/screens/common.h"
#include "ui/ui_theme.h"

namespace spark::ui::screens {
namespace {

struct SparkParticle {
    int16_t velocity_x;
    int16_t velocity_y;
    uint16_t color;
    uint8_t size;
    uint16_t delay_ms;
};

constexpr SparkParticle kParticles[] = {
    {-118, -92, colors::kMath, 3, 0},       {-91, -132, colors::kEnglish, 2, 20},
    {-56, -150, colors::kCs408, 3, 40},     {-22, -116, colors::kProject, 2, 0},
    {18, -154, colors::kPolitics, 3, 30},   {54, -126, colors::kPositive, 2, 10},
    {92, -104, colors::kMath, 3, 50},       {124, -70, colors::kEnglish, 2, 0},
    {-138, -32, colors::kProject, 2, 70},   {139, -24, colors::kCs408, 3, 80},
    {-126, 18, colors::kPolitics, 3, 100},  {121, 25, colors::kPositive, 2, 90},
    {-96, 55, colors::kEnglish, 2, 120},    {93, 61, colors::kMath, 3, 110},
    {-61, 78, colors::kCs408, 3, 140},      {58, 84, colors::kProject, 2, 130},
    {-29, 96, colors::kPositive, 2, 160},   {27, 101, colors::kPolitics, 3, 150},
};

void draw_check(Canvas& canvas, uint32_t elapsed_ms)
{
    const int radius = elapsed_ms < 260U
                           ? 10 + static_cast<int>(elapsed_ms) * 18 / 260
                           : 28;
    canvas.fill_circle(160, 97, radius, rgb565(0x12, 0x26, 0x1C));
    canvas.stroke_circle(160, 97, radius, 2, colors::kPositive);
    if (elapsed_ms >= 150U) {
        canvas.draw_line(148, 98, 157, 109, colors::kPositive);
        canvas.draw_line(157, 109, 174, 82, colors::kPositive);
        canvas.draw_line(148, 99, 157, 110, colors::kPositive);
        canvas.draw_line(157, 110, 175, 83, colors::kPositive);
    }
}

void draw_particles(Canvas& canvas, uint32_t elapsed_ms)
{
    constexpr int kOriginX = 160;
    constexpr int kOriginY = 97;
    constexpr int kGravity = 150;

    for (const auto& particle : kParticles) {
        if (elapsed_ms < particle.delay_ms) {
            continue;
        }
        const uint32_t age_ms = elapsed_ms - particle.delay_ms;
        if (age_ms > 1250U) {
            continue;
        }
        const int age = static_cast<int>(age_ms);
        const int x = kOriginX + particle.velocity_x * age / 1000;
        const int y = kOriginY + particle.velocity_y * age / 1000 +
                      kGravity * age * age / 2000000;
        canvas.fill_rounded_rect(
            {x, y, particle.size, particle.size + 1}, 1, particle.color);
    }
}

}  // namespace

void draw_completion_feedback(Canvas& canvas, const DemoModel& model, uint32_t elapsed_ms)
{
    draw_page_base(canvas, model.completed_header);
    draw_particles(canvas, elapsed_ms);
    draw_check(canvas, elapsed_ms);

    if (elapsed_ms >= 260U) {
        canvas.draw_text_center(
            160, 155, "专注完成", 27, colors::kPrimaryText, FontWeight::kBold);
    }
    if (elapsed_ms >= 520U) {
        char summary[80]{};
        std::snprintf(
            summary,
            sizeof(summary),
            "%s  %s",
            model.focus.activity,
            model.focus.elapsed);
        canvas.draw_text_center(160, 201, summary, 20, colors::kPrimaryText);
    }
}

}  // namespace spark::ui::screens
