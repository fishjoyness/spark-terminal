#pragma once

#include <cstddef>
#include <cstdint>

#include "driver/i2s_std.h"
#include "esp_err.h"

namespace spark::audio {

struct I2sWriteStats {
    std::size_t requested_bytes = 0U;
    std::size_t written_bytes = 0U;
    std::uint32_t calls = 0U;
};

// Minimal MAX98357A output used by AUDIO_DIAG. It intentionally owns only a
// TX channel; there is no LCD, network, BLE or microphone dependency here.
class AudioOutput {
public:
    static constexpr std::uint32_t kSampleRate = 16000;

    AudioOutput() = default;
    ~AudioOutput();

    AudioOutput(const AudioOutput&) = delete;
    AudioOutput& operator=(const AudioOutput&) = delete;

    static esp_err_t force_mute();

    esp_err_t init(std::uint32_t sample_rate = kSampleRate);
    esp_err_t start();
    esp_err_t play_tone(std::uint32_t frequency_hz, std::uint32_t duration_ms);
    esp_err_t play_pcm_mono_safe(
        const std::int16_t* mono_samples,
        std::size_t sample_count,
        std::uint32_t* output_peak = nullptr,
        const std::uint32_t* cancelled_generation = nullptr,
        std::uint32_t generation = 0U,
        std::uint32_t output_gain_per_mille = 1000U);
    esp_err_t play_silence(std::uint32_t duration_ms);
    esp_err_t stop();
    esp_err_t deinit();
    void reset_write_stats();
    I2sWriteStats write_stats() const;

private:
    esp_err_t write_frames(
        const std::int16_t* interleaved,
        std::size_t frame_count);
    esp_err_t write_silence_frames(std::uint32_t frame_count);

    i2s_chan_handle_t tx_channel_ = nullptr;
    double phase_ = 0.0;
    bool initialized_ = false;
    bool running_ = false;
    std::uint32_t sample_rate_ = kSampleRate;
    I2sWriteStats write_stats_{};
};

}  // namespace spark::audio
