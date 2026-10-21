#include "app/timer_store.h"

#include "app/timer_model.h"

#include "esp_err.h"
#include "esp_log.h"
#include "nvs.h"

namespace spark::app {
namespace {

constexpr char kNamespace[] = "spark_timer";
constexpr char kLastMinutesKey[] = "last_min";
constexpr char kTag[] = "spark_timer_store";
constexpr char kSyncNamespace[] = "spark_term";
constexpr char kSyncCacheKey[] = "sync_cache";

bool reclaim_sync_cache()
{
    nvs_handle_t handle = 0;
    if (nvs_open(kSyncNamespace, NVS_READWRITE, &handle) != ESP_OK) return false;
    esp_err_t result = nvs_erase_key(handle, kSyncCacheKey);
    if (result == ESP_ERR_NVS_NOT_FOUND) result = ESP_OK;
    if (result == ESP_OK) result = nvs_commit(handle);
    nvs_close(handle);
    ESP_LOGW(kTag, "TIMER_NVS_CACHE_RECLAIM result=%s", esp_err_to_name(result));
    return result == ESP_OK;
}

}  // namespace

std::uint16_t TimerStore::load() const
{
    nvs_handle_t handle = 0;
    const esp_err_t open = nvs_open(kNamespace, NVS_READONLY, &handle);
    if (open != ESP_OK) {
        ESP_LOGE(kTag, "TIMER_NVS stage=OPEN_READ err=%s", esp_err_to_name(open));
        return kDefaultTimerMinutes;
    }
    std::uint16_t stored = 0U;
    esp_err_t result = nvs_get_u16(handle, kLastMinutesKey, &stored);
    if (result == ESP_ERR_NVS_TYPE_MISMATCH) {
        std::uint32_t legacy = 0U;
        const esp_err_t legacy_result = nvs_get_u32(handle, kLastMinutesKey, &legacy);
        if (legacy_result == ESP_OK && legacy <= UINT16_MAX) {
            stored = static_cast<std::uint16_t>(legacy);
            result = ESP_OK;
            ESP_LOGW(kTag, "TIMER_NVS stage=READ migration=U32_TO_U16 value=%u",
                     static_cast<unsigned>(legacy));
        }
    }
    nvs_close(handle);
    if (result != ESP_OK && result != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGE(kTag, "TIMER_NVS stage=READ err=%s", esp_err_to_name(result));
    }
    return sanitize_timer_minutes(stored, result == ESP_OK);
}

bool TimerStore::save(std::uint16_t minutes) const
{
    if (sanitize_timer_minutes(minutes) != minutes) return false;
    nvs_handle_t handle = 0;
    const esp_err_t open = nvs_open(kNamespace, NVS_READWRITE, &handle);
    if (open != ESP_OK) {
        ESP_LOGE(kTag, "TIMER_NVS stage=OPEN_WRITE err=%s", esp_err_to_name(open));
        return false;
    }
    esp_err_t result = nvs_set_u16(handle, kLastMinutesKey, minutes);
    if (result == ESP_ERR_NVS_TYPE_MISMATCH) {
        const esp_err_t erase = nvs_erase_key(handle, kLastMinutesKey);
        result = erase == ESP_OK
            ? nvs_set_u16(handle, kLastMinutesKey, minutes)
            : erase;
        ESP_LOGW(kTag, "TIMER_NVS stage=WRITE migration=ERASE_LEGACY result=%s",
                 esp_err_to_name(result));
    }
    if (result == ESP_ERR_NVS_NOT_ENOUGH_SPACE && reclaim_sync_cache()) {
        result = nvs_set_u16(handle, kLastMinutesKey, minutes);
    }
    if (result == ESP_OK) result = nvs_commit(handle);
    nvs_close(handle);
    if (result != ESP_OK) {
        ESP_LOGE(kTag, "TIMER_NVS stage=WRITE_OR_COMMIT err=%s", esp_err_to_name(result));
    }
    return result == ESP_OK;
}

}  // namespace spark::app
