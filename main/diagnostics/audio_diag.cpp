#include "diagnostics/audio_diag.h"

#include "audio/audio_output.h"
#include "pins.h"

#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace spark::diagnostics {
namespace {

constexpr char kTag[] = "spark_audio_diag";

}  // namespace

[[noreturn]] void run_audio_diag()
{
    // This must be the first hardware action in AUDIO_DIAG.
    const esp_err_t mute_error = audio::AudioOutput::force_mute();

    ESP_LOGI(kTag, "Spark terminal AUDIO_DIAG");
    ESP_LOGI(
        kTag,
        "AMP pins: BCLK=%d LRC=%d DIN=%d SD=%d",
        static_cast<int>(pins::kAmpBclk),
        static_cast<int>(pins::kAmpLrc),
        static_cast<int>(pins::kAmpDin),
        static_cast<int>(pins::kAmpSd));
    if (mute_error != ESP_OK) {
        ESP_LOGE(kTag, "Initial AMP mute failed: %s", esp_err_to_name(mute_error));
    }

    audio::AudioOutput output;
    const esp_err_t initialization_error = output.init();
    if (initialization_error != ESP_OK) {
        audio::AudioOutput::force_mute();
        ESP_LOGE(kTag, "I2S TX initialization failed: %s", esp_err_to_name(initialization_error));
        while (true) vTaskDelay(pdMS_TO_TICKS(1000));
    }
    ESP_LOGI(kTag, "I2S TX ready");

    while (true) {
        esp_err_t error = output.start();
        if (error == ESP_OK) {
            ESP_LOGI(kTag, "AMP enabled");
            ESP_LOGI(kTag, "Playing 440 Hz");
            error = output.play_tone(440, 500);
        }
        if (error == ESP_OK) error = output.play_silence(700);
        if (error == ESP_OK) {
            ESP_LOGI(kTag, "Playing 880 Hz");
            error = output.play_tone(880, 500);
        }
        if (error == ESP_OK) error = output.play_silence(1500);
        if (error != ESP_OK) {
            ESP_LOGE(kTag, "Audio cycle failed: %s", esp_err_to_name(error));
        }
        const esp_err_t stop_error = output.stop();
        if (stop_error != ESP_OK) {
            ESP_LOGE(kTag, "Audio stop failed: %s", esp_err_to_name(stop_error));
        }
        ESP_LOGI(kTag, "AMP muted");
        vTaskDelay(pdMS_TO_TICKS(250));
    }
}

}  // namespace spark::diagnostics
