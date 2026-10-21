#include "audio/audio_input.h"

#include "pins.h"

namespace spark::audio {

AudioInput::~AudioInput()
{
    deinit();
}

esp_err_t AudioInput::init()
{
    if (initialized_) return ESP_OK;

    i2s_chan_config_t channel_configuration =
        I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    // One DMA descriptor stores 256 stereo frames:
    // 256 frames * 2 slots * 4 bytes = 2048 bytes.
    channel_configuration.dma_desc_num = 4;
    channel_configuration.dma_frame_num = 256;
    esp_err_t error =
        i2s_new_channel(&channel_configuration, nullptr, &rx_channel_);
    if (error != ESP_OK) {
        rx_channel_ = nullptr;
        return error;
    }

    i2s_std_slot_config_t slot_configuration =
        I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
            I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO);
    slot_configuration.slot_bit_width = I2S_SLOT_BIT_WIDTH_32BIT;
    slot_configuration.slot_mask = I2S_STD_SLOT_BOTH;

    const i2s_std_config_t standard_configuration{
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(kSampleRate),
        .slot_cfg = slot_configuration,
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = spark::pins::kMicBclk,
            .ws = spark::pins::kMicWs,
            .dout = I2S_GPIO_UNUSED,
            .din = spark::pins::kMicData,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };

    error = i2s_channel_init_std_mode(rx_channel_, &standard_configuration);
    if (error != ESP_OK) {
        i2s_del_channel(rx_channel_);
        rx_channel_ = nullptr;
        return error;
    }

    error = i2s_channel_enable(rx_channel_);
    if (error != ESP_OK) {
        i2s_del_channel(rx_channel_);
        rx_channel_ = nullptr;
        return error;
    }

    initialized_ = true;
    running_ = true;
    return ESP_OK;
}

esp_err_t AudioInput::read_frames(
    StereoFrame* frames,
    std::size_t frame_capacity,
    std::size_t* frames_read,
    std::uint32_t timeout_ms)
{
    if (!running_ || rx_channel_ == nullptr) return ESP_ERR_INVALID_STATE;
    if (frames == nullptr || frames_read == nullptr || frame_capacity == 0U) {
        return ESP_ERR_INVALID_ARG;
    }

    *frames_read = 0U;
    std::size_t bytes_read = 0U;
    const std::size_t bytes_requested = frame_capacity * sizeof(StereoFrame);
    const esp_err_t error = i2s_channel_read(
        rx_channel_,
        frames,
        bytes_requested,
        &bytes_read,
        timeout_ms);
    if (error != ESP_OK) return error;
    if ((bytes_read % sizeof(StereoFrame)) != 0U) return ESP_ERR_INVALID_SIZE;

    *frames_read = bytes_read / sizeof(StereoFrame);
    return *frames_read > 0U ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t AudioInput::stop()
{
    if (!running_ || rx_channel_ == nullptr) return ESP_OK;
    const esp_err_t error = i2s_channel_disable(rx_channel_);
    if (error == ESP_OK) running_ = false;
    return error;
}

esp_err_t AudioInput::deinit()
{
    const esp_err_t stop_error = stop();
    if (stop_error != ESP_OK) return stop_error;
    if (rx_channel_ == nullptr) {
        initialized_ = false;
        return ESP_OK;
    }

    const esp_err_t delete_error = i2s_del_channel(rx_channel_);
    if (delete_error == ESP_OK) {
        rx_channel_ = nullptr;
        initialized_ = false;
        running_ = false;
    }
    return delete_error;
}

std::int32_t AudioInput::decode_sample24(std::int32_t slot_word)
{
    // The wire sample occupies bits 31..8. Work in unsigned space so the
    // sign extension is explicit instead of relying on signed right shift.
    std::uint32_t sample = static_cast<std::uint32_t>(slot_word) >> 8U;
    if ((sample & 0x00800000U) != 0U) sample |= 0xFF000000U;
    return static_cast<std::int32_t>(sample);
}

}  // namespace spark::audio
