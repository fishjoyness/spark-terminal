#include "diagnostics/mic_diag.h"

#include <algorithm>
#include <array>
#include <cinttypes>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "audio/audio_input.h"
#include "pins.h"

#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace spark::diagnostics {
namespace {

constexpr char kTag[] = "spark_mic_diag";
constexpr std::size_t kFramesPerRead = 256U;
constexpr std::size_t kReadsPerReport = 8U;
constexpr std::uint32_t kReadTimeoutMs = 100U;
constexpr std::int32_t kClipThreshold24 = 0x007F0000;

struct MeterAccumulator {
    std::uint64_t sample_count = 0U;
    std::uint64_t zero_count = 0U;
    std::uint64_t clip_count = 0U;
    std::int64_t sum = 0;
    std::uint64_t sum_squares = 0U;
    std::int32_t peak = 0;

    void reset()
    {
        *this = {};
    }

    void add(std::int32_t sample24)
    {
        // Scale the signed 24-bit value to a 16-bit-like meter domain. This
        // preserves sign and leaves enough headroom for stable integer sums.
        const std::int32_t sample = sample24 / 256;
        const std::int64_t magnitude = sample < 0
            ? -static_cast<std::int64_t>(sample)
            : static_cast<std::int64_t>(sample);
        const std::int64_t magnitude24 = sample24 < 0
            ? -static_cast<std::int64_t>(sample24)
            : static_cast<std::int64_t>(sample24);

        ++sample_count;
        if (sample24 == 0) ++zero_count;
        if (magnitude24 >= kClipThreshold24) ++clip_count;
        sum += sample;
        sum_squares += static_cast<std::uint64_t>(
            static_cast<std::int64_t>(sample) * sample);
        if (magnitude > peak) peak = static_cast<std::int32_t>(magnitude);
    }
};

esp_err_t force_amp_shutdown()
{
    const gpio_config_t configuration{
        .pin_bit_mask = 1ULL << static_cast<unsigned>(pins::kAmpSd),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t error = gpio_config(&configuration);
    if (error != ESP_OK) return error;
    return gpio_set_level(pins::kAmpSd, 0);
}

void log_meter(const MeterAccumulator& meter)
{
    if (meter.sample_count == 0U) return;

    const double mean = static_cast<double>(meter.sum) /
        static_cast<double>(meter.sample_count);
    const double mean_square = static_cast<double>(meter.sum_squares) /
        static_cast<double>(meter.sample_count);
    const double variance = std::max(0.0, mean_square - mean * mean);
    const auto rms = static_cast<std::uint32_t>(std::lround(std::sqrt(variance)));
    const auto dc = static_cast<std::int32_t>(std::lround(mean));

    ESP_LOGI(
        kTag,
        "MIC rms=%" PRIu32 " peak=%" PRId32 " dc=%" PRId32,
        rms,
        meter.peak,
        dc);

    if (meter.zero_count == meter.sample_count) {
        ESP_LOGW(kTag, "MIC samples all zero");
    }
    if (meter.clip_count > 0U) {
        ESP_LOGW(
            kTag,
            "MIC clipping detected: %" PRIu64 "/%" PRIu64,
            meter.clip_count,
            meter.sample_count);
    }
    if (meter.clip_count * 10U >= meter.sample_count * 9U) {
        ESP_LOGE(kTag, "MIC samples stuck near full scale");
    }
}

}  // namespace

[[noreturn]] void run_mic_diag()
{
    // This is the first hardware action in MIC_DIAG. The amplifier remains in
    // shutdown for the entire diagnostic; MIC_DIAG never creates a TX channel.
    const esp_err_t amp_error = force_amp_shutdown();

    ESP_LOGI(kTag, "MIC SCK/BCLK=GPIO%d", static_cast<int>(pins::kMicBclk));
    ESP_LOGI(kTag, "MIC WS=GPIO%d", static_cast<int>(pins::kMicWs));
    ESP_LOGI(kTag, "MIC DATA=GPIO%d", static_cast<int>(pins::kMicData));
    ESP_LOGI(kTag, "MIC L/R=LOW -> LEFT SLOT");
    if (amp_error == ESP_OK) {
        ESP_LOGI(kTag, "AMP SD=LOW");
    } else {
        ESP_LOGE(kTag, "AMP shutdown failed: %s", esp_err_to_name(amp_error));
        while (true) vTaskDelay(pdMS_TO_TICKS(1000));
    }

    audio::AudioInput input;
    const esp_err_t error = input.init();
    if (error != ESP_OK) {
        force_amp_shutdown();
        ESP_LOGE(kTag, "I2S RX initialization failed: %s", esp_err_to_name(error));
        while (true) vTaskDelay(pdMS_TO_TICKS(1000));
    }
    ESP_LOGI(kTag, "I2S RX ready: 16000 Hz / 32-bit slot / Philips");

    static std::array<audio::AudioInput::StereoFrame, kFramesPerRead> frames{};
    MeterAccumulator meter{};
    std::size_t successful_reads = 0U;

    while (true) {
        // Reassert shutdown before every RX block so an unrelated latch change
        // cannot leave the amplifier enabled during microphone diagnosis.
        const esp_err_t shutdown_error = gpio_set_level(pins::kAmpSd, 0);
        if (shutdown_error != ESP_OK) {
            ESP_LOGE(kTag, "AMP shutdown reassert failed: %s", esp_err_to_name(shutdown_error));
            input.stop();
            force_amp_shutdown();
            while (true) vTaskDelay(pdMS_TO_TICKS(1000));
        }

        std::size_t frames_read = 0U;
        const esp_err_t read_error = input.read_frames(
            frames.data(), frames.size(), &frames_read, kReadTimeoutMs);
        if (read_error == ESP_ERR_TIMEOUT) {
            ESP_LOGE(kTag, "MIC RX timeout");
            continue;
        }
        if (read_error != ESP_OK) {
            ESP_LOGE(kTag, "MIC RX/DMA error: %s", esp_err_to_name(read_error));
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        for (std::size_t index = 0U; index < frames_read; ++index) {
            // ESP32-S3 standard stereo RX buffers are interleaved left/right.
            // L/R=GND makes INMP441 drive the first (left) word in each frame.
            meter.add(audio::AudioInput::decode_sample24(frames[index].left));
        }

        ++successful_reads;
        if (successful_reads >= kReadsPerReport) {
            log_meter(meter);
            meter.reset();
            successful_reads = 0U;
        }
    }
}

}  // namespace spark::diagnostics
