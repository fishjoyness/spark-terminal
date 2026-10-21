#include "ui/ui.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_memory_utils.h"

namespace spark::ui {
namespace {

constexpr char kTag[] = "spark_ui";
constexpr std::size_t kPageBytes = kScreenWidth * kScreenHeight * 2U;

}  // namespace

Ui::Ui(spark::lcd::LcdDisplay& display) : display_(display)
{
}

Ui::~Ui()
{
    delete canvas_;
    if (page_buffer_ != nullptr) {
        heap_caps_free(page_buffer_);
    }
}

bool Ui::init()
{
    page_buffer_ = static_cast<uint8_t*>(
        heap_caps_malloc(kPageBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (page_buffer_ == nullptr) {
        ESP_LOGW(kTag, "PSRAM page allocation failed; falling back to internal RAM");
        page_buffer_ = static_cast<uint8_t*>(heap_caps_malloc(kPageBytes, MALLOC_CAP_8BIT));
    }
    if (page_buffer_ == nullptr) {
        ESP_LOGE(kTag, "Unable to allocate the single UI page buffer (%u bytes)",
                 static_cast<unsigned>(kPageBytes));
        return false;
    }

    canvas_ = new Canvas(page_buffer_, kScreenWidth, kScreenHeight);
    if (canvas_ == nullptr) {
        ESP_LOGE(kTag, "Unable to create UI canvas");
        return false;
    }

    ESP_LOGI(kTag, "UI page buffer=%u bytes (%s)",
             static_cast<unsigned>(kPageBytes),
             esp_ptr_external_ram(page_buffer_) ? "PSRAM" : "internal fallback");
    return true;
}

Canvas& Ui::canvas()
{
    return *canvas_;
}

bool Ui::present()
{
    const esp_err_t result = display_.present(page_buffer_);
    if (result != ESP_OK) {
        ESP_LOGE(kTag, "LCD present failed: %s", esp_err_to_name(result));
        return false;
    }
    return true;
}

bool Ui::present(Rect region)
{
    const esp_err_t result = display_.present_region(
        page_buffer_,
        region.x,
        region.y,
        region.width,
        region.height,
        kScreenWidth);
    if (result != ESP_OK) {
        ESP_LOGE(kTag, "LCD region present failed: %s", esp_err_to_name(result));
        return false;
    }
    return true;
}

bool Ui::set_brightness_percent(std::uint8_t percent)
{
    return display_.set_brightness_percent(percent) == ESP_OK;
}

bool Ui::enter_sleep()
{
    const esp_err_t result = display_.enter_sleep();
    if (result != ESP_OK) {
        ESP_LOGE(kTag, "LCD sleep failed: %s", esp_err_to_name(result));
        return false;
    }
    return true;
}

}  // namespace spark::ui
