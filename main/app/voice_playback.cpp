#include "app/voice_playback.h"

#include "audio/audio_output.h"
#include "audio/pcm_stats.h"
#include "audio/voice_volume.h"

#include "esp_heap_caps.h"
#include "esp_log.h"

namespace spark::app {
namespace {

constexpr char kTag[] = "voice_playback";

}  // namespace

bool VoicePlaybackWorker::ensure_queues()
{
    if (request_queue_ == nullptr) {
        request_queue_ = xQueueCreate(1U, sizeof(Request));
    }
    if (result_queue_ == nullptr) {
        result_queue_ = xQueueCreate(1U, sizeof(VoicePlaybackResult));
    }
    return request_queue_ != nullptr && result_queue_ != nullptr;
}

bool VoicePlaybackWorker::submit(
    audio::PcmPlaybackBuffer* pcm,
    std::uint32_t generation)
{
    if (pcm == nullptr || pcm->samples == nullptr || pcm->bytes == 0U ||
        (pcm->bytes % sizeof(std::int16_t)) != 0U || pcm->sample_rate != 24000U ||
        generation == 0U || active() || task_ != nullptr || !ensure_queues()) {
        return false;
    }
    Request request{*pcm, generation};
    if (!queue_request(request)) return false;
    const BaseType_t created = xTaskCreate(
        task_entry,
        "voice_playback",
        kTaskStackBytes,
        this,
        5,
        &task_);
    if (created != pdPASS) {
        Request discarded{};
        xQueueReceive(request_queue_, &discarded, 0);
        __atomic_store_n(&active_generation_, 0U, __ATOMIC_RELEASE);
        task_ = nullptr;
        return false;
    }
    *pcm = {};
    return true;
}

bool VoicePlaybackWorker::queue_request(const Request& request)
{
    if (request_queue_ == nullptr || request.generation == 0U || active()) {
        return false;
    }
    __atomic_store_n(&active_generation_, request.generation, __ATOMIC_RELEASE);
    if (xQueueSend(request_queue_, &request, 0) != pdPASS) {
        __atomic_store_n(&active_generation_, 0U, __ATOMIC_RELEASE);
        return false;
    }
    return true;
}

void VoicePlaybackWorker::cancel_generation(std::uint32_t generation)
{
    if (generation == 0U) return;
    __atomic_store_n(&cancelled_generation_, generation, __ATOMIC_RELEASE);
    // Audible output must stop at the button edge; the worker tears down I2S
    // on its next 256-frame boundary (at most about 11 ms at 24 kHz).
    audio::AudioOutput::force_mute();
}

void VoicePlaybackWorker::set_volume_percent(std::uint8_t percent)
{
    __atomic_store_n(
        &volume_percent_,
        static_cast<std::uint32_t>(audio::sanitize_voice_volume_percent(percent)),
        __ATOMIC_RELEASE);
}

std::uint8_t VoicePlaybackWorker::volume_percent() const
{
    return static_cast<std::uint8_t>(
        __atomic_load_n(&volume_percent_, __ATOMIC_ACQUIRE));
}

bool VoicePlaybackWorker::poll(VoicePlaybackResult* result)
{
    return result != nullptr && result_queue_ != nullptr &&
           xQueueReceive(result_queue_, result, 0) == pdPASS;
}

bool VoicePlaybackWorker::active() const
{
    return __atomic_load_n(&active_generation_, __ATOMIC_ACQUIRE) != 0U;
}

void VoicePlaybackWorker::release(audio::PcmPlaybackBuffer* pcm)
{
    if (pcm != nullptr && pcm->samples != nullptr) {
        heap_caps_free(pcm->samples);
        *pcm = {};
    }
}

bool VoicePlaybackWorker::generation_cancelled(std::uint32_t generation) const
{
    return __atomic_load_n(&cancelled_generation_, __ATOMIC_ACQUIRE) == generation;
}

void VoicePlaybackWorker::task_entry(void* context)
{
    static_cast<VoicePlaybackWorker*>(context)->task_loop();
}

void VoicePlaybackWorker::task_loop()
{
    Request request{};
    if (xQueueReceive(request_queue_, &request, portMAX_DELAY) == pdPASS) {
        VoicePlaybackResult result{};
        result.generation = request.generation;
        audio::AudioOutput output;
        if (generation_cancelled(request.generation)) {
            result.cancelled = true;
        } else if (result.error == ESP_OK) {
            const audio::PcmStats pcm_stats = audio::calculate_pcm_stats(
                request.pcm.samples,
                request.pcm.bytes / sizeof(std::int16_t));
            ESP_LOGI(
                kTag,
                "VOICE_AUDIO_STATS source=QWEN bytes=%u samples=%u rms=%lu peak=%lu nonZeroPercent=%lu.%02lu saturatedPercent=%lu.%02lu",
                static_cast<unsigned>(request.pcm.bytes),
                static_cast<unsigned>(pcm_stats.sample_count),
                static_cast<unsigned long>(pcm_stats.rms),
                static_cast<unsigned long>(pcm_stats.peak),
                static_cast<unsigned long>(pcm_stats.non_zero_percent_x100 / 100U),
                static_cast<unsigned long>(pcm_stats.non_zero_percent_x100 % 100U),
                static_cast<unsigned long>(pcm_stats.saturated_percent_x100 / 100U),
                static_cast<unsigned long>(pcm_stats.saturated_percent_x100 % 100U));
            result.error = output.init(request.pcm.sample_rate);
            if (result.error == ESP_OK) result.error = output.start();
            audio::I2sWriteStats pcm_write_stats{};
            std::uint32_t measured_output_peak = 0U;
            if (result.error == ESP_OK) {
                const std::uint8_t volume_percent = this->volume_percent();
                const std::uint32_t gain_per_mille =
                    audio::voice_volume_gain_per_mille(volume_percent);
                ESP_LOGI(
                    kTag,
                    "VOICE_PLAYBACK_START bytes=%u sampleRate=%lu volumePercent=%u gainPerMille=%lu AMP_SD=HIGH",
                    static_cast<unsigned>(request.pcm.bytes),
                    static_cast<unsigned long>(request.pcm.sample_rate),
                    static_cast<unsigned>(volume_percent),
                    static_cast<unsigned long>(gain_per_mille));
                output.reset_write_stats();
                result.error = output.play_pcm_mono_safe(
                    request.pcm.samples,
                    request.pcm.bytes / sizeof(std::int16_t),
                    &measured_output_peak,
                    &cancelled_generation_,
                    request.generation,
                    gain_per_mille);
                pcm_write_stats = output.write_stats();
                ESP_LOGI(
                    kTag,
                    "VOICE_I2S_WRITE requestedBytes=%u writtenBytes=%u result=%s calls=%lu",
                    static_cast<unsigned>(pcm_write_stats.requested_bytes),
                    static_cast<unsigned>(pcm_write_stats.written_bytes),
                    result.error == ESP_OK ? "ESP_OK" : esp_err_to_name(result.error),
                    static_cast<unsigned long>(pcm_write_stats.calls));
            }
            result.cancelled = generation_cancelled(request.generation);
            if (result.error == ESP_OK && !result.cancelled) {
                result.error = output.play_silence(50U);
            }
            ESP_LOGI(
                kTag,
                "VOICE_PLAYBACK_DONE pcmBytes=%u totalRequested=%u totalWritten=%u result=%s",
                static_cast<unsigned>(request.pcm.bytes),
                static_cast<unsigned>(pcm_write_stats.requested_bytes),
                static_cast<unsigned>(pcm_write_stats.written_bytes),
                result.error == ESP_OK ? "ESP_OK" : esp_err_to_name(result.error));
        }
        audio::AudioOutput::force_mute();
        const esp_err_t deinit_error = output.deinit();
        if (result.error == ESP_OK) result.error = deinit_error;
        result.success = result.error == ESP_OK && !result.cancelled;
        release(&request.pcm);
        __atomic_store_n(&active_generation_, 0U, __ATOMIC_RELEASE);
        ESP_LOGI(
            kTag,
            "VOICE_PLAYBACK_STOP success=%s cancelled=%s stack_hwm=%u AMP_SD=LOW",
            result.success ? "true" : "false",
            result.cancelled ? "true" : "false",
            static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
        xQueueOverwrite(result_queue_, &result);
    }
    task_ = nullptr;
    ESP_LOGI(
        kTag,
        "VOICE_PLAYBACK_WORKER_EXIT internalFree=%u dmaFree=%u dmaLargest=%u psramFree=%u",
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA)),
        static_cast<unsigned>(heap_caps_get_largest_free_block(
            MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA)),
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
    vTaskDelete(nullptr);
}

}  // namespace spark::app
