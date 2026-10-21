#include "lcd/lcd_display.h"

#include <cstring>

#include "pins.h"
#include "ui/ui_theme.h"

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_panel_commands.h"
#include "esp_log.h"

namespace spark::lcd {
namespace {

constexpr char kTag[] = "spark_lcd";
constexpr spi_host_device_t kLcdHost = SPI2_HOST;
constexpr int kLcdPixelClockHz = 10 * 1000 * 1000;
// This is only a transient SPI staging strip, not the framebuffer. Keeping 16
// rows pinned 10 KiB of scarce DMA-capable internal RAM and prevented I2S RX
// from allocating its bench-tested four-descriptor ring once Wi-Fi/TLS was
// active. Four rows preserve the exact pixels while returning 7680 bytes to
// the shared DMA heap; full-frame transfers simply use more small strips.
constexpr int kDmaStripRows = 4;
constexpr std::size_t kDmaStripBytes =
    spark::ui::kScreenWidth * kDmaStripRows * 2U;
static_assert(kDmaStripBytes == 2560U);
constexpr ledc_mode_t kBacklightSpeedMode = LEDC_LOW_SPEED_MODE;
constexpr ledc_timer_t kBacklightTimer = LEDC_TIMER_0;
constexpr ledc_channel_t kBacklightChannel = LEDC_CHANNEL_0;
constexpr ledc_timer_bit_t kBacklightResolution = LEDC_TIMER_10_BIT;
constexpr std::uint32_t kBacklightMaxDuty = (1U << 10U) - 1U;

}  // namespace

LcdDisplay::~LcdDisplay()
{
    if (dma_strip_ != nullptr) {
        heap_caps_free(dma_strip_);
    }
    if (transfer_done_ != nullptr) {
        vSemaphoreDelete(transfer_done_);
    }
}

bool LcdDisplay::on_color_transfer_done(
    esp_lcd_panel_io_handle_t,
    esp_lcd_panel_io_event_data_t*,
    void* user_context)
{
    auto* display = static_cast<LcdDisplay*>(user_context);
    BaseType_t higher_priority_task_woken = pdFALSE;
    xSemaphoreGiveFromISR(display->transfer_done_, &higher_priority_task_woken);
    return higher_priority_task_woken == pdTRUE;
}

esp_err_t LcdDisplay::init()
{
    transfer_done_ = xSemaphoreCreateBinary();
    if (transfer_done_ == nullptr) {
        return ESP_ERR_NO_MEM;
    }

    dma_strip_ = static_cast<uint8_t*>(
        heap_caps_malloc(kDmaStripBytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
    if (dma_strip_ == nullptr) {
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(
        kTag,
        "LCD_DMA_BUFFER rows=%d bytes=%u",
        kDmaStripRows,
        static_cast<unsigned>(kDmaStripBytes));

    ledc_timer_config_t backlight_timer{};
    backlight_timer.speed_mode = kBacklightSpeedMode;
    backlight_timer.duty_resolution = kBacklightResolution;
    backlight_timer.timer_num = kBacklightTimer;
    backlight_timer.freq_hz = 5000;
    backlight_timer.clk_cfg = LEDC_AUTO_CLK;
    ESP_RETURN_ON_ERROR(ledc_timer_config(&backlight_timer), kTag, "BL PWM timer");
    ledc_channel_config_t backlight_channel{};
    backlight_channel.gpio_num = spark::pins::kLcdBl;
    backlight_channel.speed_mode = kBacklightSpeedMode;
    backlight_channel.channel = kBacklightChannel;
    backlight_channel.intr_type = LEDC_INTR_DISABLE;
    backlight_channel.timer_sel = kBacklightTimer;
    backlight_channel.duty = 0U;
    backlight_channel.hpoint = 0U;
    ESP_RETURN_ON_ERROR(ledc_channel_config(&backlight_channel), kTag, "BL PWM channel");

    spi_bus_config_t bus_config{};
    bus_config.mosi_io_num = spark::pins::kLcdMosi;
    bus_config.miso_io_num = -1;
    bus_config.sclk_io_num = spark::pins::kLcdClk;
    bus_config.quadwp_io_num = -1;
    bus_config.quadhd_io_num = -1;
    bus_config.max_transfer_sz = static_cast<int>(kDmaStripBytes);
    ESP_RETURN_ON_ERROR(
        spi_bus_initialize(kLcdHost, &bus_config, SPI_DMA_CH_AUTO), kTag, "SPI bus init");

    esp_lcd_panel_io_spi_config_t io_config{};
    io_config.dc_gpio_num = spark::pins::kLcdDc;
    io_config.cs_gpio_num = spark::pins::kLcdCs;
    io_config.pclk_hz = kLcdPixelClockHz;
    io_config.lcd_cmd_bits = 8;
    io_config.lcd_param_bits = 8;
    io_config.spi_mode = 0;
    io_config.trans_queue_depth = 1;
    io_config.on_color_trans_done = on_color_transfer_done;
    io_config.user_ctx = this;
    ESP_RETURN_ON_ERROR(
        esp_lcd_new_panel_io_spi(
            static_cast<esp_lcd_spi_bus_handle_t>(kLcdHost), &io_config, &io_),
        kTag,
        "panel IO init");

    esp_lcd_panel_dev_config_t panel_config{};
    panel_config.reset_gpio_num = spark::pins::kLcdRst;

    // BENCH TESTED on the exact Waveshare 2inch ST7789 module. Do not change.
    panel_config.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
    panel_config.data_endian = LCD_RGB_DATA_ENDIAN_BIG;
    panel_config.bits_per_pixel = 16;

    ESP_RETURN_ON_ERROR(
        esp_lcd_new_panel_st7789(io_, &panel_config, &panel_), kTag, "ST7789 init");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(panel_), kTag, "panel reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(panel_), kTag, "panel init");

    // These three calls are the BENCH TESTED 320x240 landscape transform.
    ESP_RETURN_ON_ERROR(esp_lcd_panel_invert_color(panel_, true), kTag, "panel invert");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_swap_xy(panel_, true), kTag, "panel swap XY");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_mirror(panel_, false, true), kTag, "panel mirror");

    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(panel_, true), kTag, "panel on");
    // Keep BL dark until the first complete framebuffer is transferred. The
    // ST7789 GRAM survives Deep Sleep on this board and may still contain the
    // previous Goodbye frame while the CPU is booting.
    ESP_LOGI(kTag, "ST7789 ready: 320x240, RGB565, BL held off until first frame");
    return ESP_OK;
}

esp_err_t LcdDisplay::set_backlight(bool enabled)
{
    const std::uint32_t duty = enabled
        ? kBacklightMaxDuty * brightness_percent_ / 100U
        : 0U;
    ESP_RETURN_ON_ERROR(
        ledc_set_duty(kBacklightSpeedMode, kBacklightChannel, duty), kTag, "BL duty");
    return ledc_update_duty(kBacklightSpeedMode, kBacklightChannel);
}

esp_err_t LcdDisplay::set_brightness_percent(std::uint8_t percent)
{
    if (percent < 20U || percent > 100U || percent % 10U != 0U) {
        return ESP_ERR_INVALID_ARG;
    }
    brightness_percent_ = percent;
    return backlight_revealed_ ? set_backlight(true) : ESP_OK;
}

esp_err_t LcdDisplay::enter_sleep()
{
    ESP_RETURN_ON_ERROR(set_backlight(false), kTag, "BL off for sleep");
    backlight_revealed_ = false;
    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(panel_, false), kTag, "panel off");
    ESP_RETURN_ON_ERROR(
        esp_lcd_panel_io_tx_param(io_, LCD_CMD_SLPIN, nullptr, 0U),
        kTag,
        "panel sleep in");
    vTaskDelay(pdMS_TO_TICKS(120));
    return ESP_OK;
}

esp_err_t LcdDisplay::present(const uint8_t* rgb565_big_endian_frame)
{
    ESP_RETURN_ON_ERROR(present_region(
        rgb565_big_endian_frame,
        0,
        0,
        spark::ui::kScreenWidth,
        spark::ui::kScreenHeight,
        spark::ui::kScreenWidth), kTag, "present first full frame");
    if (!backlight_revealed_) {
        ESP_RETURN_ON_ERROR(set_backlight(true), kTag, "reveal first full frame");
        backlight_revealed_ = true;
        ESP_LOGI(kTag, "LCD_FIRST_FRAME_REVEALED");
    }
    return ESP_OK;
}

esp_err_t LcdDisplay::present_region(
    const uint8_t* rgb565_big_endian_frame,
    int x,
    int y,
    int width,
    int height,
    int source_stride_pixels)
{
    if (panel_ == nullptr || dma_strip_ == nullptr || rgb565_big_endian_frame == nullptr) {
        return ESP_ERR_INVALID_STATE;
    }
    if (x < 0 || y < 0 || width <= 0 || height <= 0 ||
        x + width > spark::ui::kScreenWidth ||
        y + height > spark::ui::kScreenHeight ||
        source_stride_pixels < x + width) {
        return ESP_ERR_INVALID_ARG;
    }

    const std::size_t row_bytes = static_cast<std::size_t>(width) * 2U;
    const std::size_t source_stride_bytes =
        static_cast<std::size_t>(source_stride_pixels) * 2U;
    for (int top = 0; top < height; top += kDmaStripRows) {
        const int rows =
            (top + kDmaStripRows <= height)
                ? kDmaStripRows
                : height - top;
        for (int row = 0; row < rows; ++row) {
            const std::size_t source_offset =
                static_cast<std::size_t>(y + top + row) * source_stride_bytes +
                static_cast<std::size_t>(x) * 2U;
            std::memcpy(
                dma_strip_ + static_cast<std::size_t>(row) * row_bytes,
                rgb565_big_endian_frame + source_offset,
                row_bytes);
        }

        ESP_RETURN_ON_ERROR(
            esp_lcd_panel_draw_bitmap(
                panel_, x, y + top, x + width, y + top + rows, dma_strip_),
            kTag,
            "draw strip");

        if (xSemaphoreTake(transfer_done_, pdMS_TO_TICKS(1000)) != pdTRUE) {
            ESP_LOGE(kTag, "Timed out waiting for LCD DMA at y=%d", y + top);
            return ESP_ERR_TIMEOUT;
        }
    }
    return ESP_OK;
}

}  // namespace spark::lcd
