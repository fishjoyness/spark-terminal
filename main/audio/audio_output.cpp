#include "audio/audio_output.h"
#include "audio/pcm_gain.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

#include "pins.h"

#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"

namespace spark::audio {
namespace {

constexpr std::size_t kFramesPerChunk = 256;
constexpr std::int16_t kTestAmplitude = 6553;  // About 20% of INT16_MAX.
constexpr double kTwoPi = 6.28318530717958647692;
constexpr char kTag[] = "audio_output";

}  // namespace

AudioOutput::~AudioOutput()
{
    deinit();
}

esp_err_t AudioOutput::force_mute()
{
    const gpio_config_t configuration{
        .pin_bit_mask = 1ULL << static_cast<unsigned>(spark::pins::kAmpSd),
        // Keep output drive enabled and input sensing enabled so the playback
        // path can verify the physical SD pin level after asserting it.
        .mode = GPIO_MODE_INPUT_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    const esp_err_t error = gpio_config(&configuration);
    if (error != ESP_OK) return error;
    const esp_err_t set_error = gpio_set_level(spark::pins::kAmpSd, 0);
    if (set_error == ESP_OK) ESP_LOGI(kTag, "AMP_SD_SET level=LOW");
    return set_error;
}

esp_err_t AudioOutput::init(std::uint32_t sample_rate)
{
    if (initialized_) return ESP_OK;
    if (sample_rate < 8000U || sample_rate > 48000U) return ESP_ERR_INVALID_ARG;
    esp_err_t error = force_mute();
    if (error != ESP_OK) return error;

    i2s_chan_config_t channel_configuration =
        I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    error = i2s_new_channel(&channel_configuration, &tx_channel_, nullptr);
    if (error != ESP_OK) {
        tx_channel_ = nullptr;
        return error;
    }

    const i2s_std_config_t standard_configuration{
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(sample_rate),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
            I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = spark::pins::kAmpBclk,
            .ws = spark::pins::kAmpLrc,
            .dout = spark::pins::kAmpDin,
            .din = I2S_GPIO_UNUSED,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };
    error = i2s_channel_init_std_mode(tx_channel_, &standard_configuration);
    if (error != ESP_OK) {
        i2s_del_channel(tx_channel_);
        tx_channel_ = nullptr;
        return error;
    }
    initialized_ = true;
    sample_rate_ = sample_rate;
    reset_write_stats();
    ESP_LOGI(
        kTag,
        "VOICE_I2S_TX_READY sampleRate=%lu slotMode=STEREO slotMask=BOTH dataBits=16 slotBits=16 format=PHILIPS wsHz=%lu bclkHz=%lu monoPacking=DUPLICATE_LR",
        static_cast<unsigned long>(sample_rate_),
        static_cast<unsigned long>(sample_rate_),
        static_cast<unsigned long>(sample_rate_ * 2U * 16U));
    return ESP_OK;
}

esp_err_t AudioOutput::start()
{
    if (!initialized_ || tx_channel_ == nullptr) return ESP_ERR_INVALID_STATE;
    if (running_) return ESP_OK;
    esp_err_t error = i2s_channel_enable(tx_channel_);
    if (error != ESP_OK) {
        force_mute();
        return error;
    }
    running_ = true;
    error = gpio_set_level(spark::pins::kAmpSd, 1);
    if (error == ESP_OK) {
        ESP_LOGI(kTag, "AMP_SD_SET level=HIGH");
        const int readback = gpio_get_level(spark::pins::kAmpSd);
        ESP_LOGI(
            kTag,
            "AMP_SD_READBACK level=%s",
            readback == 1 ? "HIGH" : "LOW");
        if (readback != 1) error = ESP_FAIL;
    }
    if (error != ESP_OK) {
        i2s_channel_disable(tx_channel_);
        running_ = false;
        force_mute();
    }
    return error;
}

esp_err_t AudioOutput::play_tone(
    std::uint32_t frequency_hz,
    std::uint32_t duration_ms)
{
    if (!running_ || frequency_hz == 0U) return ESP_ERR_INVALID_STATE;
    std::uint32_t remaining_frames =
        static_cast<std::uint32_t>((static_cast<std::uint64_t>(sample_rate_) * duration_ms) / 1000U);
    const double phase_step =
        kTwoPi * static_cast<double>(frequency_hz) / static_cast<double>(sample_rate_);
    std::array<std::int16_t, kFramesPerChunk * 2U> samples{};

    while (remaining_frames > 0U) {
        const std::size_t frames = std::min<std::size_t>(remaining_frames, kFramesPerChunk);
        for (std::size_t frame = 0; frame < frames; ++frame) {
            const auto sample = static_cast<std::int16_t>(
                std::sin(phase_) * static_cast<double>(kTestAmplitude));
            samples[frame * 2U] = sample;
            samples[frame * 2U + 1U] = sample;
            phase_ += phase_step;
            if (phase_ >= kTwoPi) phase_ -= kTwoPi;
        }
        const esp_err_t error = write_frames(samples.data(), frames);
        if (error != ESP_OK) return error;
        remaining_frames -= static_cast<std::uint32_t>(frames);
    }
    return ESP_OK;
}

esp_err_t AudioOutput::play_pcm_mono_safe(
    const std::int16_t* mono_samples,
    std::size_t sample_count,
    std::uint32_t* output_peak,
    const std::uint32_t* cancelled_generation,
    std::uint32_t generation,
    std::uint32_t output_gain_per_mille)
{
    if (!running_) return ESP_ERR_INVALID_STATE;
    if (mono_samples == nullptr && sample_count > 0U) return ESP_ERR_INVALID_ARG;
    if (output_gain_per_mille > 1000U) return ESP_ERR_INVALID_ARG;

    std::array<std::int16_t, kFramesPerChunk * 2U> interleaved{};
    std::uint32_t measured_output_peak = 0U;
    std::size_t offset = 0U;
    while (offset < sample_count) {
        if (cancelled_generation != nullptr &&
            __atomic_load_n(cancelled_generation, __ATOMIC_ACQUIRE) == generation) {
            return ESP_ERR_INVALID_STATE;
        }
        const std::size_t frames =
            std::min<std::size_t>(sample_count - offset, kFramesPerChunk);
        for (std::size_t frame = 0U; frame < frames; ++frame) {
            const auto sample = apply_pcm_gain_per_mille(
                mono_samples[offset + frame], output_gain_per_mille);
            const std::int32_t magnitude = sample < 0
                ? -static_cast<std::int32_t>(sample)
                : static_cast<std::int32_t>(sample);
            measured_output_peak = std::max(
                measured_output_peak, static_cast<std::uint32_t>(magnitude));
            interleaved[frame * 2U] = sample;
            interleaved[frame * 2U + 1U] = sample;
        }
        const esp_err_t error = write_frames(interleaved.data(), frames);
        if (error != ESP_OK) return error;
        offset += frames;
    }
    if (output_peak != nullptr) *output_peak = measured_output_peak;
    return ESP_OK;
}

esp_err_t AudioOutput::write_frames(
    const std::int16_t* interleaved,
    std::size_t frame_count)
{
    const std::size_t byte_count = frame_count * 2U * sizeof(std::int16_t);
    std::size_t bytes_written = 0U;
    const esp_err_t error = i2s_channel_write(
        tx_channel_, interleaved, byte_count, &bytes_written, portMAX_DELAY);
    write_stats_.requested_bytes += byte_count;
    write_stats_.written_bytes += bytes_written;
    ++write_stats_.calls;
    if (error != ESP_OK || bytes_written != byte_count) {
        ESP_LOGE(
            kTag,
            "VOICE_I2S_WRITE requestedBytes=%u writtenBytes=%u result=%s",
            static_cast<unsigned>(byte_count),
            static_cast<unsigned>(bytes_written),
            error == ESP_OK ? "SHORT_WRITE" : esp_err_to_name(error));
        return error == ESP_OK ? ESP_ERR_INVALID_SIZE : error;
    }
    return ESP_OK;
}

esp_err_t AudioOutput::write_silence_frames(std::uint32_t frame_count)
{
    if (!running_) return ESP_ERR_INVALID_STATE;
    std::array<std::int16_t, kFramesPerChunk * 2U> silence{};
    while (frame_count > 0U) {
        const std::size_t frames = std::min<std::size_t>(frame_count, kFramesPerChunk);
        const esp_err_t error = write_frames(silence.data(), frames);
        if (error != ESP_OK) return error;
        frame_count -= static_cast<std::uint32_t>(frames);
    }
    return ESP_OK;
}

void AudioOutput::reset_write_stats()
{
    write_stats_ = {};
}

I2sWriteStats AudioOutput::write_stats() const
{
    return write_stats_;
}

esp_err_t AudioOutput::play_silence(std::uint32_t duration_ms)
{
    const std::uint32_t frames =
        static_cast<std::uint32_t>((static_cast<std::uint64_t>(sample_rate_) * duration_ms) / 1000U);
    return write_silence_frames(frames);
}

esp_err_t AudioOutput::stop()
{
    if (!initialized_ || tx_channel_ == nullptr) return force_mute();
    esp_err_t result = ESP_OK;
    if (running_) {
        // Send a short all-zero tail before stopping clocks and muting SD.
        const esp_err_t silence_error = write_silence_frames(sample_rate_ / 50U);
        const esp_err_t disable_error = i2s_channel_disable(tx_channel_);
        if (silence_error != ESP_OK) result = silence_error;
        if (result == ESP_OK && disable_error != ESP_OK) result = disable_error;
        if (disable_error == ESP_OK) running_ = false;
    }
    const esp_err_t mute_error = force_mute();
    return result == ESP_OK ? mute_error : result;
}

esp_err_t AudioOutput::deinit()
{
    const bool had_channel = tx_channel_ != nullptr;
    const esp_err_t stop_error = stop();
    if (stop_error != ESP_OK) return stop_error;
    if (tx_channel_ == nullptr) {
        initialized_ = false;
        return ESP_OK;
    }

    const esp_err_t delete_error = i2s_del_channel(tx_channel_);
    if (delete_error == ESP_OK) {
        tx_channel_ = nullptr;
        initialized_ = false;
        running_ = false;
    }
    if (had_channel) {
        ESP_LOGI(
            kTag,
            "VOICE_I2S_TX_RELEASED stop=%s delete=%s AMP_SD=LOW",
            esp_err_to_name(stop_error),
            esp_err_to_name(delete_error));
    }
    return delete_error;
}

}  // namespace spark::audio
