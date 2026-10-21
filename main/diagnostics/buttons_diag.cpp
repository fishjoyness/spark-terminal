#include "diagnostics/buttons_diag.h"

#include "input/buttons.h"
#include "pins.h"

#include "esp_err.h"
#include "esp_log.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace spark::diagnostics {
namespace {

constexpr char kTag[] = "spark_button_diag";
constexpr int kPollIntervalMs = 10;

void log_event(const char* color, spark::input::ButtonEvent event)
{
    switch (event) {
        case spark::input::ButtonEvent::kNone:
            return;
        case spark::input::ButtonEvent::kShort:
            ESP_LOGI(kTag, "%s_SHORT", color);
            return;
        case spark::input::ButtonEvent::kLong:
            ESP_LOGI(kTag, "%s_LONG", color);
            return;
    }
}

}  // namespace

[[noreturn]] void run_buttons_diag()
{
    spark::input::Buttons buttons(
        spark::pins::kGreenButton,
        spark::pins::kRedButton);
    ESP_ERROR_CHECK(buttons.init());

    ESP_LOGI(kTag, "BUTTON_DIAG ready: GREEN=GPIO%d RED=GPIO%d",
             static_cast<int>(spark::pins::kGreenButton),
             static_cast<int>(spark::pins::kRedButton));
    ESP_LOGI(kTag, "Initial raw: green=%d red=%d",
             buttons.green_raw_level(), buttons.red_raw_level());
    ESP_LOGI(kTag, "GPIO7/8 GREEN/RED are BENCH TESTED");

    while (true) {
        const spark::input::ButtonsEvents events = buttons.poll();

        if (events.green_raw_changed || events.red_raw_changed) {
            ESP_LOGI(kTag, "RAW green=%d red=%d", events.green_raw, events.red_raw);
        }
        log_event("GREEN", events.green);
        log_event("RED", events.red);

        vTaskDelay(pdMS_TO_TICKS(kPollIntervalMs));
    }
}

}  // namespace spark::diagnostics
