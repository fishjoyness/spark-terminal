#include "app/brightness_store.h"

#include "app/brightness.h"

#include "esp_log.h"
#include "nvs.h"

namespace spark::app {
namespace {

constexpr char kTag[] = "brightness";
constexpr char kNamespace[] = "spark_display";
constexpr char kPercentKey[] = "brightness";

}  // namespace

std::uint8_t BrightnessStore::load() const
{
    nvs_handle_t handle = 0;
    if (nvs_open(kNamespace, NVS_READONLY, &handle) != ESP_OK) {
        return kDefaultBrightnessPercent;
    }
    std::uint8_t stored = kDefaultBrightnessPercent;
    const esp_err_t result = nvs_get_u8(handle, kPercentKey, &stored);
    nvs_close(handle);
    if (result != ESP_OK || !brightness_percent_valid(stored)) {
        ESP_LOGW(kTag, "BRIGHTNESS_LOAD source=DEFAULT percent=%u", kDefaultBrightnessPercent);
        return kDefaultBrightnessPercent;
    }
    ESP_LOGI(kTag, "BRIGHTNESS_LOAD source=NVS percent=%u", stored);
    return stored;
}

bool BrightnessStore::save(std::uint8_t percent) const
{
    if (!brightness_percent_valid(percent)) return false;
    nvs_handle_t handle = 0;
    if (nvs_open(kNamespace, NVS_READWRITE, &handle) != ESP_OK) return false;
    esp_err_t result = nvs_set_u8(handle, kPercentKey, percent);
    if (result == ESP_OK) result = nvs_commit(handle);
    nvs_close(handle);
    ESP_LOGI(kTag, "BRIGHTNESS_SAVE percent=%u result=%s", percent,
             result == ESP_OK ? "OK" : esp_err_to_name(result));
    return result == ESP_OK;
}

}  // namespace spark::app
