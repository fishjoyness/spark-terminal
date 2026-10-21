#include "app/voice_volume_store.h"

#include "audio/voice_volume.h"

#include "esp_log.h"
#include "nvs.h"

namespace spark::app {
namespace {

constexpr char kTag[] = "voice_volume";
// ESP-IDF NVS keys are limited to 15 characters. Together these identify the
// product setting named voice_volume_percent without truncating an NVS key.
constexpr char kNamespace[] = "spark_audio";
constexpr char kPercentKey[] = "voice_vol_pct";

}  // namespace

std::uint8_t VoiceVolumeStore::load() const
{
    nvs_handle_t handle = 0;
    if (nvs_open(kNamespace, NVS_READONLY, &handle) != ESP_OK) {
        ESP_LOGI(kTag, "VOICE_VOLUME_LOAD source=DEFAULT percent=%u",
                 audio::kDefaultVoiceVolumePercent);
        return audio::kDefaultVoiceVolumePercent;
    }
    std::uint8_t stored = audio::kDefaultVoiceVolumePercent;
    const esp_err_t read = nvs_get_u8(handle, kPercentKey, &stored);
    nvs_close(handle);
    if (read == ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGI(kTag, "VOICE_VOLUME_LOAD source=DEFAULT percent=%u",
                 audio::kDefaultVoiceVolumePercent);
        return audio::kDefaultVoiceVolumePercent;
    }
    if (read != ESP_OK || !audio::voice_volume_percent_valid(stored)) {
        ESP_LOGW(kTag, "VOICE_VOLUME_LOAD source=INVALID fallback=%u",
                 audio::kDefaultVoiceVolumePercent);
        return audio::kDefaultVoiceVolumePercent;
    }
    ESP_LOGI(kTag, "VOICE_VOLUME_LOAD source=NVS percent=%u", stored);
    return stored;
}

bool VoiceVolumeStore::save(std::uint8_t percent) const
{
    if (!audio::voice_volume_percent_valid(percent)) return false;
    nvs_handle_t handle = 0;
    if (nvs_open(kNamespace, NVS_READWRITE, &handle) != ESP_OK) return false;
    esp_err_t result = nvs_set_u8(handle, kPercentKey, percent);
    if (result == ESP_OK) result = nvs_commit(handle);
    nvs_close(handle);
    ESP_LOGI(kTag, "VOICE_VOLUME_SAVE percent=%u result=%s",
             percent, result == ESP_OK ? "OK" : esp_err_to_name(result));
    return result == ESP_OK;
}

}  // namespace spark::app
