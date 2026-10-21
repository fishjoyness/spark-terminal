#include "app/alarm_store.h"

#include "esp_err.h"
#include "esp_log.h"
#include "nvs.h"

namespace spark::app {
namespace {
constexpr char kNamespace[] = "spark_alarm";
constexpr char kAlarmKey[] = "alarms_v1";
constexpr char kTag[] = "spark_alarm_store";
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
    ESP_LOGW(kTag, "ALARM_NVS_CACHE_RECLAIM result=%s", esp_err_to_name(result));
    return result == ESP_OK;
}
}

bool AlarmStore::load(AlarmModel& model) const
{
    nvs_handle_t handle = 0;
    const esp_err_t open = nvs_open(kNamespace, NVS_READONLY, &handle);
    if (open != ESP_OK) {
        ESP_LOGE(kTag, "ALARM_NVS stage=OPEN_READ err=%s", esp_err_to_name(open));
        return false;
    }
    AlarmPersistedData data{};
    std::size_t size = sizeof(data);
    const esp_err_t result = nvs_get_blob(handle, kAlarmKey, &data, &size);
    nvs_close(handle);
    if (result != ESP_OK && result != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGE(kTag, "ALARM_NVS stage=READ err=%s size=%u expected=%u",
                 esp_err_to_name(result), static_cast<unsigned>(size),
                 static_cast<unsigned>(sizeof(data)));
    }
    return result == ESP_OK && size == sizeof(data) && model.import_data(data);
}

bool AlarmStore::save(const AlarmModel& model) const
{
    nvs_handle_t handle = 0;
    const esp_err_t open = nvs_open(kNamespace, NVS_READWRITE, &handle);
    if (open != ESP_OK) {
        ESP_LOGE(kTag, "ALARM_NVS stage=OPEN_WRITE err=%s", esp_err_to_name(open));
        return false;
    }
    const AlarmPersistedData data = model.export_data();
    esp_err_t result = nvs_set_blob(handle, kAlarmKey, &data, sizeof(data));
    if (result == ESP_ERR_NVS_NOT_ENOUGH_SPACE && reclaim_sync_cache()) {
        result = nvs_set_blob(handle, kAlarmKey, &data, sizeof(data));
    }
    if (result == ESP_OK) result = nvs_commit(handle);
    nvs_close(handle);
    if (result != ESP_OK) {
        ESP_LOGE(kTag, "ALARM_NVS stage=WRITE_OR_COMMIT err=%s", esp_err_to_name(result));
    }
    return result == ESP_OK;
}

}  // namespace spark::app
