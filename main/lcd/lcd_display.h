#pragma once

#include <cstddef>
#include <cstdint>

#include "esp_err.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

namespace spark::lcd {

class LcdDisplay {
public:
    LcdDisplay() = default;
    ~LcdDisplay();

    LcdDisplay(const LcdDisplay&) = delete;
    LcdDisplay& operator=(const LcdDisplay&) = delete;

    esp_err_t init();
    esp_err_t present(const uint8_t* rgb565_big_endian_frame);
    esp_err_t present_region(
        const uint8_t* rgb565_big_endian_frame,
        int x,
        int y,
        int width,
        int height,
        int source_stride_pixels);
    esp_err_t set_backlight(bool enabled);
    esp_err_t set_brightness_percent(std::uint8_t percent);
    esp_err_t enter_sleep();

private:
    static bool on_color_transfer_done(
        esp_lcd_panel_io_handle_t panel_io,
        esp_lcd_panel_io_event_data_t* event_data,
        void* user_context);

    esp_lcd_panel_io_handle_t io_ = nullptr;
    esp_lcd_panel_handle_t panel_ = nullptr;
    SemaphoreHandle_t transfer_done_ = nullptr;
    uint8_t* dma_strip_ = nullptr;
    std::uint8_t brightness_percent_ = 100U;
    bool backlight_revealed_ = false;
};

}  // namespace spark::lcd
