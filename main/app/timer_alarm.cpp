#include "app/timer_alarm.h"

#include <array>

#include "audio/audio_output.h"

#include "esp_heap_caps.h"
#include "esp_log.h"

namespace spark::app {
namespace {

constexpr char kTag[] = "timer_alarm";
constexpr std::uint32_t kAlarmSampleRate = 24000U;
constexpr std::array<std::uint32_t, 3> kToneFrequencies{784U, 988U, 1175U};
constexpr std::uint32_t kToneDurationMs = 160U;
constexpr std::uint32_t kInterToneGapMs = 90U;
constexpr std::uint32_t kRepeatGapSliceMs = 25U;
constexpr std::uint32_t kRepeatGapMs = 900U;

}  // namespace

bool TimerAlarmWorker::trigger(std::uint16_t duration_minutes)
{
    if (task_ != nullptr || active_.exchange(true, std::memory_order_acq_rel)) {
        return false;
    }
    duration_minutes_.store(duration_minutes, std::memory_order_release);
    stop_requested_.store(false, std::memory_order_release);
    if (xTaskCreate(
            task_entry,
            "timer_alarm",
            kTaskStackBytes,
            this,
            6,
            &task_) != pdPASS) {
        task_ = nullptr;
        active_.store(false, std::memory_order_release);
        return false;
    }
    return true;
}

void TimerAlarmWorker::stop()
{
    stop_requested_.store(true, std::memory_order_release);
    // The task checks the flag between short tone/gap chunks. Muting SD here
    // makes the audible stop immediate without touching the I2S owner.
    audio::AudioOutput::force_mute();
}

bool TimerAlarmWorker::active() const
{
    return active_.load(std::memory_order_acquire);
}

void TimerAlarmWorker::task_entry(void* context)
{
    static_cast<TimerAlarmWorker*>(context)->task_loop();
}

void TimerAlarmWorker::task_loop()
{
    audio::AudioOutput output;
    esp_err_t result = output.init(kAlarmSampleRate);
    if (result == ESP_OK && !stop_requested_.load(std::memory_order_acquire)) {
        result = output.start();
    }
        ESP_LOGI(
            kTag,
            "TIMER_ALARM_AUDIO_START minutes=%u sampleRate=%lu amplitude=20%% halfDuplex=true",
            static_cast<unsigned>(duration_minutes_.load(std::memory_order_relaxed)),
            static_cast<unsigned long>(kAlarmSampleRate));

        while (result == ESP_OK && !stop_requested_.load(std::memory_order_acquire)) {
            for (const std::uint32_t frequency : kToneFrequencies) {
                if (stop_requested_.load(std::memory_order_acquire)) break;
                result = output.play_tone(frequency, kToneDurationMs);
                if (result != ESP_OK || stop_requested_.load(std::memory_order_acquire)) break;
                result = output.play_silence(kInterToneGapMs);
                if (result != ESP_OK) break;
            }
            for (std::uint32_t elapsed = 0U;
                 result == ESP_OK && elapsed < kRepeatGapMs &&
                 !stop_requested_.load(std::memory_order_acquire);
                 elapsed += kRepeatGapSliceMs) {
                result = output.play_silence(kRepeatGapSliceMs);
            }
        }

        audio::AudioOutput::force_mute();
        const esp_err_t deinit_result = output.deinit();
        ESP_LOGI(
            kTag,
            "TIMER_ALARM_AUDIO_STOP result=%s deinit=%s AMP_SD=LOW",
            result == ESP_OK ? "ESP_OK" : esp_err_to_name(result),
            esp_err_to_name(deinit_result));
    active_.store(false, std::memory_order_release);
    task_ = nullptr;
    ESP_LOGI(
        kTag,
        "TIMER_ALARM_WORKER_EXIT internalFree=%u dmaFree=%u dmaLargest=%u psramFree=%u stackHwm=%u",
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA)),
        static_cast<unsigned>(heap_caps_get_largest_free_block(
            MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA)),
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)),
        static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
    vTaskDelete(nullptr);
}

}  // namespace spark::app
