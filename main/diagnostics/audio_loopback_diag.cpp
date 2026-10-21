#include "diagnostics/audio_loopback_diag.h"

#include <algorithm>
#include <array>
#include <cinttypes>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "audio/audio_input.h"
#include "audio/audio_output.h"

#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace spark::diagnostics {
namespace {

constexpr char kTag[] = "spark_loopback";
constexpr std::uint32_t kSampleRate = 16000U;
constexpr std::uint32_t kRecordSeconds = 5U;
constexpr std::size_t kRecordingSampleCount =
    static_cast<std::size_t>(kSampleRate) * kRecordSeconds;
constexpr std::size_t kRecordingBytes =
    kRecordingSampleCount * sizeof(std::int16_t);
constexpr std::size_t kFramesPerRead = 256U;
constexpr std::uint32_t kReadTimeoutMs = 100U;
constexpr std::uint32_t kMicSettleTimeMs = 2000U;
constexpr std::uint32_t kPlaybackTailMs = 50U;
constexpr std::int32_t kClipThreshold24 = 0x007F0000;

static_assert(kRecordingSampleCount == 80000U);
static_assert(kRecordingBytes == 160000U);

struct CaptureStats {
    std::uint64_t sample_count = 0U;
    std::uint64_t nonzero_count = 0U;
    std::uint64_t clip_count = 0U;
    std::int64_t sum = 0;
    std::uint64_t sum_squares = 0U;
    std::uint32_t peak = 0U;

    void add(std::int16_t pcm, std::int32_t sample24)
    {
        const std::int64_t pcm_value = pcm;
        const std::uint64_t pcm_magnitude = pcm_value < 0
            ? static_cast<std::uint64_t>(-pcm_value)
            : static_cast<std::uint64_t>(pcm_value);
        const std::int64_t sample24_value = sample24;
        const std::uint64_t magnitude24 = sample24_value < 0
            ? static_cast<std::uint64_t>(-sample24_value)
            : static_cast<std::uint64_t>(sample24_value);

        ++sample_count;
        if (pcm != 0) ++nonzero_count;
        if (magnitude24 >= static_cast<std::uint64_t>(kClipThreshold24)) {
            ++clip_count;
        }
        sum += pcm_value;
        sum_squares += static_cast<std::uint64_t>(pcm_value * pcm_value);
        peak = std::max(peak, static_cast<std::uint32_t>(pcm_magnitude));
    }
};

std::int16_t sample24_to_pcm16(std::int32_t sample24)
{
    // The INMP441 value is signed 24-bit. Divide by 2^8 to map its complete
    // numeric range to signed 16-bit without relying on signed right shift.
    const std::int32_t scaled = sample24 / 256;
    return static_cast<std::int16_t>(
        std::clamp<std::int32_t>(scaled, INT16_MIN, INT16_MAX));
}

void log_capture_stats(const CaptureStats& stats)
{
    const double mean = static_cast<double>(stats.sum) /
        static_cast<double>(stats.sample_count);
    const double mean_square = static_cast<double>(stats.sum_squares) /
        static_cast<double>(stats.sample_count);
    const double variance = std::max(0.0, mean_square - mean * mean);
    const auto rms = static_cast<std::uint32_t>(std::lround(std::sqrt(variance)));
    const auto dc = static_cast<std::int32_t>(std::lround(mean));

    ESP_LOGI(
        kTag,
        "rms=%" PRIu32 " peak=%" PRIu32 " dc=%" PRId32
        " samples=%" PRIu64 " clipping=%" PRIu64,
        rms,
        stats.peak,
        dc,
        stats.sample_count,
        stats.clip_count);
}

esp_err_t capture_pcm(std::int16_t* recording, CaptureStats* stats)
{
    audio::AudioInput input;
    esp_err_t error = input.init();
    if (error != ESP_OK) {
        ESP_LOGE(kTag, "MIC RX initialization failed: %s", esp_err_to_name(error));
        return error;
    }

    vTaskDelay(pdMS_TO_TICKS(kMicSettleTimeMs));
    ESP_LOGI(kTag, "RECORDING 5s");

    // i2s_channel_read() copies from the driver's internal DMA buffers into
    // this small internal-RAM block. Only the long-term PCM store is PSRAM.
    static std::array<audio::AudioInput::StereoFrame, kFramesPerRead> frames{};
    std::size_t captured = 0U;
    while (captured < kRecordingSampleCount) {
        const std::size_t requested =
            std::min(kFramesPerRead, kRecordingSampleCount - captured);
        std::size_t frames_read = 0U;
        error = input.read_frames(
            frames.data(), requested, &frames_read, kReadTimeoutMs);
        if (error == ESP_ERR_TIMEOUT) {
            ESP_LOGE(kTag, "MIC RX timeout; capture aborted");
            break;
        }
        if (error != ESP_OK) {
            ESP_LOGE(
                kTag,
                "MIC RX/DMA error: %s; capture aborted",
                esp_err_to_name(error));
            break;
        }
        if (frames_read == 0U || captured + frames_read > kRecordingSampleCount) {
            error = ESP_ERR_INVALID_SIZE;
            ESP_LOGE(kTag, "MIC RX invalid frame count; capture aborted");
            break;
        }

        for (std::size_t index = 0U; index < frames_read; ++index) {
            const std::int32_t sample24 =
                audio::AudioInput::decode_sample24(frames[index].left);
            const std::int16_t pcm = sample24_to_pcm16(sample24);
            recording[captured++] = pcm;
            stats->add(pcm, sample24);
        }
    }

    const esp_err_t deinit_error = input.deinit();
    if (deinit_error != ESP_OK) {
        ESP_LOGE(kTag, "MIC RX stop/deinit failed: %s", esp_err_to_name(deinit_error));
        return deinit_error;
    }
    if (error != ESP_OK) return error;
    if (captured != kRecordingSampleCount) return ESP_ERR_INVALID_SIZE;
    return ESP_OK;
}

esp_err_t playback_pcm(
    const std::int16_t* recording,
    std::uint32_t source_peak)
{
    // This function is called only after capture_pcm() has disabled and
    // deleted the RX channel, so shared GPIO15/16 are never driven by RX/TX
    // simultaneously.
    audio::AudioOutput output;
    esp_err_t error = output.init();
    if (error == ESP_OK) error = output.start();
    if (error == ESP_OK) {
        // This uses the exact init/start/tone path already BENCH TESTED by
        // AUDIO_DIAG, isolating shared-clock handoff and AMP enable failures.
        ESP_LOGI(kTag, "PLAYBACK SELF TEST");
        error = output.play_tone(440U, 500U);
    }
    if (error == ESP_OK) error = output.play_silence(300U);

    std::uint32_t output_peak = 0U;
    if (error == ESP_OK) {
        ESP_LOGI(kTag, "PLAYBACK RECORDED PCM");
        ESP_LOGI(kTag, "PLAYBACK source_peak=%" PRIu32, source_peak);
        ESP_LOGI(kTag, "PLAYBACK gain=1.0");
        error = output.play_pcm_mono_safe(
            recording, kRecordingSampleCount, &output_peak);
    }
    if (error == ESP_OK) {
        ESP_LOGI(kTag, "PLAYBACK output_peak=%" PRIu32, output_peak);
    }
    if (error == ESP_OK) error = output.play_silence(kPlaybackTailMs);

    // The requested half-duplex shutdown order is: tail silence, AMP_SD LOW,
    // then disable/delete TX. AudioOutput::deinit() may write one additional
    // zero tail while muted before it stops the clocks.
    const esp_err_t mute_error = audio::AudioOutput::force_mute();
    if (error == ESP_OK) error = mute_error;
    const esp_err_t deinit_error = output.deinit();
    if (error == ESP_OK) error = deinit_error;
    if (error != ESP_OK) {
        audio::AudioOutput::force_mute();
        ESP_LOGE(kTag, "Audio playback/stop failed: %s", esp_err_to_name(error));
    }
    return error;
}

[[noreturn]] void finish_and_idle(std::int16_t* recording, bool success)
{
    audio::AudioOutput::force_mute();
    heap_caps_free(recording);
    if (success) {
        ESP_LOGI(kTag, "LOOPBACK COMPLETE");
    } else {
        ESP_LOGE(kTag, "LOOPBACK FAILED; AMP remains muted");
    }
    while (true) vTaskDelay(pdMS_TO_TICKS(1000));
}

}  // namespace

[[noreturn]] void run_audio_loopback_diag()
{
    // First hardware action: keep the amplifier shut down throughout capture.
    const esp_err_t mute_error = audio::AudioOutput::force_mute();

    ESP_LOGI(kTag, "Spark terminal AUDIO_LOOPBACK_DIAG");
    ESP_LOGI(kTag, "RECORD 16000Hz / 5s / mono");
    if (mute_error != ESP_OK) {
        ESP_LOGE(kTag, "Initial AMP mute failed: %s", esp_err_to_name(mute_error));
        while (true) vTaskDelay(pdMS_TO_TICKS(1000));
    }
    ESP_LOGI(kTag, "AMP muted during capture");

    auto* recording = static_cast<std::int16_t*>(
        heap_caps_malloc(kRecordingBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (recording == nullptr) {
        ESP_LOGE(kTag, "PSRAM recording buffer allocation failed: %u bytes",
                 static_cast<unsigned>(kRecordingBytes));
        while (true) vTaskDelay(pdMS_TO_TICKS(1000));
    }
    ESP_LOGI(
        kTag,
        "PSRAM recording buffer: %u bytes",
        static_cast<unsigned>(kRecordingBytes));

    CaptureStats stats{};
    const esp_err_t capture_error = capture_pcm(recording, &stats);
    if (capture_error != ESP_OK) finish_and_idle(recording, false);

    ESP_LOGI(kTag, "CAPTURE COMPLETE");
    log_capture_stats(stats);
    ESP_LOGI(kTag, "CAPTURE peak=%" PRIu32, stats.peak);

    if (stats.nonzero_count == 0U) {
        ESP_LOGE(kTag, "MIC samples all zero; playback blocked");
        finish_and_idle(recording, false);
    }
    if (stats.clip_count > 0U) {
        ESP_LOGE(kTag, "MIC clipping detected; playback blocked");
        finish_and_idle(recording, false);
    }

    const esp_err_t playback_error = playback_pcm(recording, stats.peak);
    finish_and_idle(recording, playback_error == ESP_OK);
}

}  // namespace spark::diagnostics
