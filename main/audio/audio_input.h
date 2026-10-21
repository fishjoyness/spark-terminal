#pragma once

#include <cstddef>
#include <cstdint>

#include "driver/i2s_std.h"
#include "esp_err.h"

namespace spark::audio {

// Shared, bench-tested INMP441 input used by MIC_DIAG, AUDIO_LOOPBACK_DIAG,
// and LOCAL_INTERACTIVE. It owns only an RX channel on I2S0; callers must
// deinit RX before any mode creates TX on the shared clock pins.
class AudioInput {
public:
    static constexpr std::uint32_t kSampleRate = 16000;

    struct StereoFrame {
        std::int32_t left;
        std::int32_t right;
    };

    AudioInput() = default;
    ~AudioInput();

    AudioInput(const AudioInput&) = delete;
    AudioInput& operator=(const AudioInput&) = delete;

    esp_err_t init();
    esp_err_t read_frames(
        StereoFrame* frames,
        std::size_t frame_capacity,
        std::size_t* frames_read,
        std::uint32_t timeout_ms);
    esp_err_t stop();
    esp_err_t deinit();

    // INMP441 provides a signed 24-bit sample in the high 24 bits of a
    // 32-bit I2S slot. This function performs explicit sign extension.
    static std::int32_t decode_sample24(std::int32_t slot_word);

private:
    i2s_chan_handle_t rx_channel_ = nullptr;
    bool initialized_ = false;
    bool running_ = false;
};

static_assert(sizeof(AudioInput::StereoFrame) == 8U);

}  // namespace spark::audio
