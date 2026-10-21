#include "ui/ui_demo.h"

#include <array>

#include "data/activity_catalog.h"
#include "ui/demo_data.h"
#include "ui/screens/screens.h"

#include "esp_log.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace spark::ui {
namespace {

constexpr char kTag[] = "spark_ui_demo";
constexpr uint32_t kPageHoldMs = 3000;

std::size_t utf8_codepoint_count(const char* text)
{
    std::size_t count = 0;
    const char* cursor = text;
    while (*cursor != '\0') {
        decode_utf8(cursor);
        ++count;
    }
    return count;
}

constexpr char kDemoVoiceAnswer[] = "今天已专注 2 小时 06 分，完成 4 次。";

std::array<MenuItem, 5> make_subject_items()
{
    std::array<MenuItem, 5> items{};
    for (std::size_t index = 0; index < data::subject_count(); ++index) {
        items[index] = {
            data::subject_at(index).name,
            subject_color_for_order(index),
        };
    }
    return items;
}

std::array<MenuItem, 4> make_activity_items(std::size_t subject_index)
{
    std::array<MenuItem, 4> items{};
    const auto& subject = data::subject_at(subject_index);
    for (std::size_t index = 0; index < subject.activity_count; ++index) {
        items[index] = {
            subject.activities[index].name,
            subject_color_for_order(subject_index),
        };
    }
    return items;
}

}  // namespace

UiDemo::UiDemo(Ui& ui) : ui_(ui), model_(make_demo_model())
{
}

bool UiDemo::present(const char* step_name, uint32_t hold_ms)
{
    ESP_LOGI(kTag, "UI_DEMO: %s", step_name);
    if (!ui_.present()) {
        ESP_LOGE(kTag, "UI_DEMO stopped at %s", step_name);
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(hold_ms));
    return true;
}

bool UiDemo::present_frame(uint32_t frame_ms)
{
    if (!ui_.present()) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(frame_ms));
    return true;
}

bool UiDemo::animate_completion()
{
    ESP_LOGI(kTag, "UI_DEMO: Completion feedback animation");
    constexpr uint32_t kFrameMs = 50;
    for (uint32_t elapsed = 0; elapsed <= 1800U; elapsed += kFrameMs) {
        screens::draw_completion_feedback(ui_.canvas(), model_, elapsed);
        if (!present_frame(kFrameMs)) {
            return false;
        }
    }
    return true;
}

bool UiDemo::animate_voice_processing()
{
    ESP_LOGI(kTag, "UI_DEMO: Voice PROCESSING full-screen page");
    for (uint32_t elapsed = 0; elapsed < 1200U; elapsed += 100U) {
        screens::draw_voice_page(
            ui_.canvas(), {VoiceState::kProcessing, nullptr, 0U, elapsed});
        if (!present_frame(100U)) {
            return false;
        }
    }
    return true;
}

bool UiDemo::animate_voice_answer()
{
    ESP_LOGI(kTag, "UI_DEMO: Voice SPEAKING full-screen page (fixture text only)");
    const std::size_t total = utf8_codepoint_count(kDemoVoiceAnswer);
    for (std::size_t visible = 1; visible <= total; ++visible) {
        screens::draw_voice_page(
            ui_.canvas(),
            {VoiceState::kSpeaking, kDemoVoiceAnswer, visible,
             static_cast<uint32_t>(visible * 90U)});
        if (!present_frame(90U)) {
            return false;
        }
    }
    return present_frame(1200U);
}

void UiDemo::run()
{
    const auto subject_items = make_subject_items();
    const auto math_activity_items = make_activity_items(0U);
    const auto& math = data::subject_at(0U);

    screens::draw_splash(ui_.canvas());
    if (!present("Splash", 1500)) {
        return;
    }

    while (true) {
        screens::draw_voice_home(ui_.canvas(), model_.header, model_.data_status);
        if (!present("Voice home", kPageHoldMs)) return;

        screens::draw_running(ui_.canvas(), model_);
        if (!present("Running", kPageHoldMs)) return;

        screens::draw_schedule(
            ui_.canvas(), model_.header, model_.schedule, 2U, 0U,
            model_.data_status);
        if (!present("Schedule", kPageHoldMs)) return;

        screens::draw_achievement(ui_.canvas(), model_);
        if (!present("Achievements", kPageHoldMs)) return;

        screens::draw_subject_menu(
            ui_.canvas(), model_.header,
            subject_items.data(), data::subject_count(), 3U);
        if (!present("Subject menu / boundary window", kPageHoldMs)) return;

        screens::draw_activity_menu(
            ui_.canvas(), model_.header, math.name,
            math_activity_items.data(), math.activity_count, 1U);
        if (!present("Activity menu / selected row", kPageHoldMs)) return;

        screens::draw_ready_to_start(
            ui_.canvas(), model_.header,
            math.activities[1].focus_label, SubjectColor::kMath);
        if (!present("Ready to START", kPageHoldMs)) return;

        screens::draw_complete_confirm(ui_.canvas(), model_);
        if (!present("COMPLETE confirm", kPageHoldMs)) return;

        if (!animate_completion()) return;

        screens::draw_voice_page(
            ui_.canvas(), {VoiceState::kListening, nullptr, 0U, 0U});
        if (!present("Voice LISTENING full-screen page", 2500)) return;

        if (!animate_voice_processing()) return;

        if (!animate_voice_answer()) return;

        screens::draw_voice_page(
            ui_.canvas(), {VoiceState::kLocalOnly, nullptr, 0U, 0U});
        if (!present("Voice LOCAL_ONLY full-screen page", 3000)) return;

        screens::draw_voice_page(
            ui_.canvas(), {VoiceState::kError, nullptr, 0U, 0U});
        if (!present("Voice ERROR full-screen page", 3000)) return;

        screens::draw_ambient(ui_.canvas(), model_);
        if (!present("Ambient / low-brightness visual", kPageHoldMs)) return;
    }
}

}  // namespace spark::ui
