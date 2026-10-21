#include "network/device_api_provider.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <strings.h>

#include "cJSON.h"
#include "app/weekly_stats.h"
#include "network/bounded_http_capture.h"
#include "network/tls_heap_diagnostics.h"
#include "network/http_request_gate.h"
#include "esp_crt_bundle.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "nvs.h"

namespace spark::network {
namespace {

constexpr char kTag[] = "spark_device_api";
constexpr char kNvsNamespace[] = "spark_term";
constexpr char kOfficialApiBaseUrl[] = "https://api.spark.yelujoy.cn";
constexpr char kSyncCacheKey[] = "sync_cache";
constexpr char kFocusSequenceKey[] = "focus_seq";
constexpr char kFocusOutboxKey[] = "focus_outbox";
constexpr std::uint32_t kCacheMagic = 0x53594E43U;
constexpr std::uint32_t kCacheVersion = 6U;
constexpr std::size_t kResponseCapacity = 40U * 1024U;
constexpr int kSupportedCatalogVersion = 2;
constexpr std::uint32_t kNotifySync = 1U << 0U;
constexpr std::uint32_t kNotifyFocus = 1U << 1U;

bool erase_rebuildable_sync_cache(nvs_handle_t handle, const char* reason)
{
    const esp_err_t erase = nvs_erase_key(handle, kSyncCacheKey);
    if (erase != ESP_OK && erase != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGE(kTag, "TERMINAL_SYNC_CACHE_RECLAIM reason=%s stage=ERASE err=%s",
                 reason, esp_err_to_name(erase));
        return false;
    }
    if (erase == ESP_ERR_NVS_NOT_FOUND) return true;
    const esp_err_t commit = nvs_commit(handle);
    ESP_LOGW(kTag, "TERMINAL_SYNC_CACHE_RECLAIM reason=%s stage=COMMIT result=%s",
             reason, esp_err_to_name(commit));
    return commit == ESP_OK;
}

struct HttpCapture {
    BoundedHttpCapture body{};
    char* etag = nullptr;
    std::size_t etag_capacity = 0;
};

bool copy_json_string(
    const cJSON* object,
    const char* name,
    char* output,
    std::size_t output_size,
    bool required);

std::uint32_t fnv1a32(const void* data, std::size_t length)
{
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    std::uint32_t hash = 2166136261U;
    for (std::size_t index = 0; index < length; ++index) {
        hash ^= bytes[index];
        hash *= 16777619U;
    }
    return hash;
}

void make_uuid_v4(char output[37])
{
    std::uint8_t bytes[16]{};
    esp_fill_random(bytes, sizeof(bytes));
    bytes[6] = static_cast<std::uint8_t>((bytes[6] & 0x0FU) | 0x40U);
    bytes[8] = static_cast<std::uint8_t>((bytes[8] & 0x3FU) | 0x80U);
    std::snprintf(
        output,
        37,
        "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
        bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7],
        bytes[8], bytes[9], bytes[10], bytes[11], bytes[12], bytes[13], bytes[14], bytes[15]);
}

bool json_string_equals(const cJSON* object, const char* name, const char* expected)
{
    const cJSON* item = cJSON_IsObject(object)
        ? cJSON_GetObjectItemCaseSensitive(object, name)
        : nullptr;
    return cJSON_IsString(item) && item->valuestring != nullptr &&
           std::strcmp(item->valuestring, expected) == 0;
}

void log_focus_http_failure(const char* stage, int status, const char* response, std::size_t length)
{
    char code[64]{};
    cJSON* root = cJSON_ParseWithLength(response, length);
    if (root != nullptr) {
        copy_json_string(root, "code", code, sizeof(code), false);
        cJSON_Delete(root);
    }
    if (status == 401) {
        ESP_LOGE(kTag, "TERMINAL_SYNC_DEVICE_AUTH_FAILED stage=%s", stage);
    } else {
        ESP_LOGE(
            kTag,
            "TERMINAL_SYNC_BACKEND_FAILED stage=%s status=%d code=%s",
            stage,
            status,
            code[0] != '\0' ? code : "-");
    }
}

esp_err_t http_event_handler(esp_http_client_event_t* event)
{
    auto* capture = static_cast<HttpCapture*>(event->user_data);
    if (capture == nullptr) {
        return ESP_OK;
    }
    if (event->event_id == HTTP_EVENT_ON_DATA && event->data_len > 0) {
        if (!append_bounded_http_data(
                capture->body, event->data,
                static_cast<std::size_t>(event->data_len))) {
            return ESP_FAIL;
        }
    } else if (event->event_id == HTTP_EVENT_ON_HEADER &&
               event->header_key != nullptr && event->header_value != nullptr &&
               strcasecmp(event->header_key, "ETag") == 0 && capture->etag != nullptr &&
               capture->etag_capacity > 0U) {
        std::snprintf(
            capture->etag, capture->etag_capacity, "%s", event->header_value);
    }
    return ESP_OK;
}

bool copy_json_string(
    const cJSON* object,
    const char* name,
    char* output,
    std::size_t output_size,
    bool required = true)
{
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(object, name);
    if (!cJSON_IsString(item) || item->valuestring == nullptr) {
        if (output != nullptr && output_size > 0U) {
            output[0] = '\0';
        }
        return !required;
    }
    std::snprintf(output, output_size, "%s", item->valuestring);
    return true;
}

bool copy_nvs_string(nvs_handle_t handle, const char* key, char* output, std::size_t size)
{
    std::size_t required = size;
    const esp_err_t error = nvs_get_str(handle, key, output, &required);
    return error == ESP_OK && output[0] != '\0';
}

bool parse_plan(const cJSON* object, DeviceApiProvider::ApiPlan& plan)
{
    if (!cJSON_IsObject(object)) return false;
    const cJSON* slot = cJSON_GetObjectItemCaseSensitive(object, "slotOrder");
    if (!cJSON_IsNumber(slot) || slot->valueint < 0 || slot->valueint >= 12) {
        return false;
    }
    plan = {};
    plan.slot_order = slot->valueint;
    if (!copy_json_string(object, "slotStart", plan.start, sizeof(plan.start)) ||
        !copy_json_string(object, "slotEnd", plan.end, sizeof(plan.end))) {
        return false;
    }
    const cJSON* content = cJSON_GetObjectItemCaseSensitive(object, "plannedContent");
    if (cJSON_IsString(content) && content->valuestring != nullptr &&
        content->valuestring[0] != '\0') {
        const std::size_t original_bytes = std::strlen(content->valuestring);
        std::size_t stored_bytes = std::min(original_bytes, sizeof(plan.content) - 1U);
        while (stored_bytes > 0U &&
               (static_cast<unsigned char>(content->valuestring[stored_bytes]) & 0xC0U) ==
                   0x80U) {
            --stored_bytes;
        }
        std::memcpy(plan.content, content->valuestring, stored_bytes);
        plan.content[stored_bytes] = '\0';
        if (stored_bytes < original_bytes) {
            ESP_LOGW(
                kTag,
                "SCHEDULE_TEXT_TRUNCATED originalBytes=%u storedBytes=%u",
                static_cast<unsigned>(original_bytes),
                static_cast<unsigned>(stored_bytes));
        }
        plan.has_content = true;
    } else if (!cJSON_IsNull(content)) {
        return false;
    }
    return true;
}

bool parse_weekly_stats(const cJSON* data, app::WeeklyStatsValues& output)
{
    output = {};
    const cJSON* weekly = cJSON_IsObject(data)
        ? cJSON_GetObjectItemCaseSensitive(data, "weeklyStats")
        : nullptr;
    if (!cJSON_IsObject(weekly)) return false;
    const cJSON* seconds =
        cJSON_GetObjectItemCaseSensitive(weekly, "completedFocusSeconds");
    const cJSON* count = cJSON_GetObjectItemCaseSensitive(weekly, "completedCount");
    const cJSON* days = cJSON_GetObjectItemCaseSensitive(weekly, "elapsedNaturalDays");
    return cJSON_IsNumber(seconds) && cJSON_IsNumber(count) && cJSON_IsNumber(days) &&
           app::validate_weekly_stats(
               seconds->valuedouble, count->valuedouble, days->valuedouble, output);
}

struct ParsedActiveFocus {
    bool available = false;
    std::uint64_t id = 0U;
    int version = 0;
    char activity_code[65]{};
    char label[97]{};
    std::uint32_t elapsed_seconds = 0U;
};

bool parse_active_focus(
    const cJSON* data,
    const app::LocalClock& clock,
    std::int64_t anchor_us,
    ParsedActiveFocus& output)
{
    output = {};
    const cJSON* focus = cJSON_IsObject(data)
        ? cJSON_GetObjectItemCaseSensitive(data, "currentFocus")
        : nullptr;
    if (cJSON_IsNull(focus)) return true;
    if (!cJSON_IsObject(focus)) return false;
    const cJSON* id = cJSON_GetObjectItemCaseSensitive(focus, "id");
    const cJSON* version = cJSON_GetObjectItemCaseSensitive(focus, "version");
    char status[16]{};
    char started_at[40]{};
    if (!cJSON_IsNumber(id) || id->valuedouble <= 0 ||
        !cJSON_IsNumber(version) || version->valueint < 0 ||
        !copy_json_string(focus, "status", status, sizeof(status)) ||
        std::strcmp(status, "RUNNING") != 0 ||
        !copy_json_string(focus, "startedAt", started_at, sizeof(started_at)) ||
        !copy_json_string(focus, "activityCode", output.activity_code,
                          sizeof(output.activity_code)) ||
        !copy_json_string(focus, "categoryName", output.label,
                          sizeof(output.label)) ||
        !clock.elapsed_seconds_since(started_at, anchor_us, output.elapsed_seconds)) {
        return false;
    }
    output.available = true;
    output.id = static_cast<std::uint64_t>(id->valuedouble);
    output.version = version->valueint;
    return true;
}

int current_slot_from_hour(int hour)
{
    return ((hour - 4 + 24) % 24) / 2;
}

}  // namespace

DeviceApiProvider::DeviceApiProvider()
{
    mutex_ = xSemaphoreCreateMutex();
    snapshot_.source = app::SnapshotSource::kDeviceApiWaiting;
    snapshot_.revision = revision_;
    std::snprintf(snapshot_.current_plan_time_range, sizeof(snapshot_.current_plan_time_range), "--:-- - --:--");
    std::snprintf(snapshot_.current_plan_title, sizeof(snapshot_.current_plan_title), "待同步");
    std::snprintf(snapshot_.next_plan_time_range, sizeof(snapshot_.next_plan_time_range), "--:-- - --:--");
    std::snprintf(snapshot_.next_plan_title, sizeof(snapshot_.next_plan_title), "暂无");
    std::snprintf(snapshot_.schedule[0].time, sizeof(snapshot_.schedule[0].time), "--:--");
    std::snprintf(snapshot_.schedule[0].title, sizeof(snapshot_.schedule[0].title), "待同步");
    snapshot_.schedule_count = 1U;
    std::snprintf(snapshot_.schedule_range, sizeof(snapshot_.schedule_range), "0 / 0");
    refresh_clock(0);
    if (mutex_ != nullptr && load_cache()) {
        ESP_LOGI(kTag, "TERMINAL_SYNC_CACHE_LOADED source=STALE");
    }
    focus_outbox_ready_ = mutex_ != nullptr && load_focus_outbox();
}

bool DeviceApiProvider::start()
{
    if (mutex_ == nullptr || !focus_outbox_ready_ || task_ != nullptr) return false;
    if (xTaskCreate(
            task_entry,
            "spark_terminal_sync",
            8192,
            this,
            3,
            &task_) != pdPASS) {
        return false;
    }
    request_sync(app::SyncTrigger::kStartup);
    return true;
}

void DeviceApiProvider::copy_snapshot(app::TerminalSnapshot& output) const
{
    if (mutex_ != nullptr && xSemaphoreTake(mutex_, portMAX_DELAY) == pdTRUE) {
        output = snapshot_;
        xSemaphoreGive(mutex_);
    }
}

bool DeviceApiProvider::refresh_clock(int64_t monotonic_us)
{
    if (mutex_ == nullptr || xSemaphoreTake(mutex_, portMAX_DELAY) != pdTRUE) {
        return false;
    }
    const bool changed = clock_.refresh(
        monotonic_us,
        snapshot_.date_and_weekday,
        sizeof(snapshot_.date_and_weekday),
        snapshot_.time,
        sizeof(snapshot_.time));
    char iso8601[32]{};
    if (clock_.format_iso8601(monotonic_us, iso8601, sizeof(iso8601))) {
        std::memcpy(snapshot_.business_date, iso8601, 10U);
        snapshot_.business_date[10] = '\0';
    }
    xSemaphoreGive(mutex_);
    return changed;
}

std::int64_t DeviceApiProvider::utc_seconds_at(std::int64_t monotonic_us) const
{
    if (mutex_ == nullptr || xSemaphoreTake(mutex_, portMAX_DELAY) != pdTRUE) {
        return 0;
    }
    const std::int64_t result = clock_.utc_seconds_at(monotonic_us);
    xSemaphoreGive(mutex_);
    return result;
}

bool DeviceApiProvider::consume_data_change()
{
    if (mutex_ == nullptr || xSemaphoreTake(mutex_, portMAX_DELAY) != pdTRUE) {
        return false;
    }
    const bool changed = consumed_revision_ != revision_;
    consumed_revision_ = revision_;
    xSemaphoreGive(mutex_);
    return changed;
}

bool DeviceApiProvider::sync_in_progress() const
{
    return sync_in_progress_.load(std::memory_order_relaxed);
}

const char* DeviceApiProvider::clock_source_name() const
{
    return clock_.source_name();
}

const char* DeviceApiProvider::source_name() const
{
    return "PRODUCTION/device-v1";
}

bool DeviceApiProvider::focus_commands_enabled() const
{
    return true;
}

const char* DeviceApiProvider::focus_write_mode_name() const
{
    return "DEVICE_V1_ASYNC";
}

bool DeviceApiProvider::allocate_sequence(std::uint64_t& sequence)
{
    nvs_handle_t handle = 0;
    const esp_err_t open = nvs_open(kNvsNamespace, NVS_READWRITE, &handle);
    if (open != ESP_OK) {
        ESP_LOGE(kTag, "FOCUS_SEQUENCE_NVS stage=OPEN err=%s", esp_err_to_name(open));
        nvs_stats_t stats{};
        if (nvs_get_stats(nullptr, &stats) == ESP_OK) {
            ESP_LOGE(kTag, "FOCUS_SEQUENCE_NVS_STATS used=%u free=%u total=%u namespaces=%u",
                     static_cast<unsigned>(stats.used_entries),
                     static_cast<unsigned>(stats.free_entries),
                     static_cast<unsigned>(stats.total_entries),
                     static_cast<unsigned>(stats.namespace_count));
        }
        return false;
    }
    std::uint64_t next = 0U;
    esp_err_t read = nvs_get_u64(handle, kFocusSequenceKey, &next);
    bool migrate_type = false;
    if (read == ESP_ERR_NVS_TYPE_MISMATCH) {
        std::uint32_t legacy_u32 = 0U;
        const esp_err_t legacy_read = nvs_get_u32(handle, kFocusSequenceKey, &legacy_u32);
        if (legacy_read == ESP_OK) {
            next = legacy_u32;
            migrate_type = true;
            ESP_LOGW(kTag, "FOCUS_SEQUENCE_NVS stage=READ migration=U32_TO_U64 value=%u",
                     static_cast<unsigned>(legacy_u32));
        } else {
            std::int64_t legacy_i64 = 0;
            const esp_err_t legacy_i64_read =
                nvs_get_i64(handle, kFocusSequenceKey, &legacy_i64);
            if (legacy_i64_read == ESP_OK && legacy_i64 >= 0) {
                next = static_cast<std::uint64_t>(legacy_i64);
                migrate_type = true;
                ESP_LOGW(kTag, "FOCUS_SEQUENCE_NVS stage=READ migration=I64_TO_U64");
            }
        }
    }
    if (read != ESP_OK && read != ESP_ERR_NVS_NOT_FOUND) {
        if (!migrate_type) {
            ESP_LOGE(kTag, "FOCUS_SEQUENCE_NVS stage=READ err=%s", esp_err_to_name(read));
            nvs_close(handle);
            return false;
        }
    }
    if (migrate_type) {
        const esp_err_t erase = nvs_erase_key(handle, kFocusSequenceKey);
        if (erase != ESP_OK) {
            ESP_LOGE(kTag, "FOCUS_SEQUENCE_NVS stage=MIGRATE_ERASE err=%s",
                     esp_err_to_name(erase));
            nvs_close(handle);
            return false;
        }
    }
    if (next == UINT64_MAX) {
        ESP_LOGE(kTag, "FOCUS_SEQUENCE_NVS stage=WRITE err=SEQUENCE_EXHAUSTED");
        nvs_close(handle);
        return false;
    }
    esp_err_t write = nvs_set_u64(handle, kFocusSequenceKey, next + 1U);
    if (write == ESP_ERR_NVS_NOT_ENOUGH_SPACE
            && erase_rebuildable_sync_cache(handle, "FOCUS_SEQUENCE")) {
        write = nvs_set_u64(handle, kFocusSequenceKey, next + 1U);
    }
    const esp_err_t commit = write == ESP_OK ? nvs_commit(handle) : write;
    nvs_close(handle);
    if (commit != ESP_OK) {
        ESP_LOGE(kTag, "FOCUS_SEQUENCE_NVS stage=%s err=%s",
                 write == ESP_OK ? "COMMIT" : "WRITE", esp_err_to_name(commit));
        return false;
    }
    sequence = next;
    ESP_LOGI(kTag, "FOCUS_SEQUENCE_NVS stage=COMMIT result=OK sequence=%llu migrated=%s",
             static_cast<unsigned long long>(sequence), migrate_type ? "true" : "false");
    return true;
}

bool DeviceApiProvider::load_focus_outbox()
{
    nvs_handle_t handle = 0;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &handle) != ESP_OK) {
        app::seal_focus_outbox(focus_outbox_);
        return true;
    }
    std::size_t bytes = sizeof(focus_outbox_);
    const esp_err_t result = nvs_get_blob(handle, kFocusOutboxKey, &focus_outbox_, &bytes);
    nvs_close(handle);
    if (result == ESP_ERR_NVS_NOT_FOUND) {
        focus_outbox_ = app::FocusOutboxData{};
        app::seal_focus_outbox(focus_outbox_);
        return true;
    }
    if (result != ESP_OK || bytes != sizeof(focus_outbox_) ||
        !app::focus_outbox_valid(focus_outbox_)) {
        ESP_LOGE(kTag, "FOCUS_OUTBOX_LOAD result=CORRUPT_OR_UNREADABLE err=%s bytes=%u",
                 esp_err_to_name(result), static_cast<unsigned>(bytes));
        return false;
    }
    focus_recovery_pending_ = app::focus_outbox_running(focus_outbox_) != nullptr;
    ESP_LOGI(kTag, "FOCUS_OUTBOX_LOAD count=%u recovery=%s generation=%lu",
             static_cast<unsigned>(focus_outbox_.count),
             focus_recovery_pending_ ? "required" : "none",
             static_cast<unsigned long>(focus_outbox_.generation));
    return true;
}

bool DeviceApiProvider::save_focus_outbox_locked()
{
    if (!app::focus_outbox_valid(focus_outbox_)) return false;
    nvs_handle_t handle = 0;
    esp_err_t result = nvs_open(kNvsNamespace, NVS_READWRITE, &handle);
    if (result == ESP_OK) {
        result = nvs_set_blob(handle, kFocusOutboxKey, &focus_outbox_, sizeof(focus_outbox_));
    }
    if (result == ESP_OK) result = nvs_commit(handle);
    if (handle != 0) nvs_close(handle);
    if (result != ESP_OK) {
        ESP_LOGE(kTag, "FOCUS_OUTBOX_SAVE result=%s", esp_err_to_name(result));
        return false;
    }
    return true;
}

bool DeviceApiProvider::begin_focus(
    const char* subject_code,
    const char* activity_code,
    int64_t now_us)
{
    if (subject_code == nullptr || subject_code[0] == '\0' ||
        activity_code == nullptr || activity_code[0] == '\0') return false;
    app::FocusOutboxRecord record{};
    if (!allocate_sequence(record.start_sequence) ||
        !clock_.format_iso8601(now_us, record.started_at, sizeof(record.started_at))) {
        ESP_LOGE(kTag, "TERMINAL_SYNC_COMMAND_PERSIST_FAILED type=START");
        return false;
    }
    make_uuid_v4(record.record_id);
    if (std::snprintf(
            record.subject_code,
            sizeof(record.subject_code),
            "%s",
            subject_code) >= static_cast<int>(sizeof(record.subject_code)) ||
        std::snprintf(
            record.activity_code,
            sizeof(record.activity_code),
            "%s",
            activity_code) >= static_cast<int>(sizeof(record.activity_code))) {
        return false;
    }
    if (xSemaphoreTake(mutex_, portMAX_DELAY) != pdTRUE) return false;
    const app::FocusOutboxData previous = focus_outbox_;
    const bool appended = app::focus_outbox_append(focus_outbox_, record) &&
        save_focus_outbox_locked();
    if (!appended) focus_outbox_ = previous;
    xSemaphoreGive(mutex_);
    if (!appended) return false;
    ESP_LOGI(kTag, "FOCUS_START_REQUEST subjectCode=%s activityCode=%s",
             record.subject_code, record.activity_code);
    if (task_ != nullptr) xTaskNotify(task_, kNotifyFocus, eSetBits);
    return true;
}

bool DeviceApiProvider::finish_focus(uint32_t duration_seconds, int64_t now_us)
{
    std::uint64_t sequence = 0U;
    char request_id[37]{};
    char ended_at[32]{};
    if (!allocate_sequence(sequence) ||
        !clock_.format_iso8601(now_us, ended_at, sizeof(ended_at))) {
        ESP_LOGE(kTag, "TERMINAL_SYNC_COMMAND_PERSIST_FAILED type=COMPLETE");
        return false;
    }
    make_uuid_v4(request_id);
    if (xSemaphoreTake(mutex_, portMAX_DELAY) != pdTRUE) return false;
    const auto* running = app::focus_outbox_running(focus_outbox_);
    if (running == nullptr) {
        xSemaphoreGive(mutex_);
        ESP_LOGE(kTag, "FOCUS_COMPLETE_FAILED error=NO_DURABLE_RUNNING_RECORD");
        return false;
    }
    char record_id[37]{};
    std::snprintf(record_id, sizeof(record_id), "%s", running->record_id);
    const app::FocusOutboxData previous = focus_outbox_;
    const bool completed = app::focus_outbox_complete(
        focus_outbox_, record_id, request_id, sequence, ended_at, duration_seconds) &&
        save_focus_outbox_locked();
    if (!completed) focus_outbox_ = previous;
    xSemaphoreGive(mutex_);
    if (!completed) return false;
    ESP_LOGI(kTag, "FOCUS_COMPLETE_REQUEST recordId=%s duration=%lu endedAt=%s",
             record_id, static_cast<unsigned long>(duration_seconds), ended_at);
    if (task_ != nullptr) xTaskNotify(task_, kNotifyFocus, eSetBits);
    return true;
}

bool DeviceApiProvider::checkpoint_focus(uint32_t duration_seconds)
{
    if (duration_seconds == 0U || duration_seconds % 300U != 0U) return true;
    if (xSemaphoreTake(mutex_, portMAX_DELAY) != pdTRUE) return false;
    const auto* running = app::focus_outbox_running(focus_outbox_);
    if (running == nullptr || duration_seconds <= running->checkpoint_seconds) {
        xSemaphoreGive(mutex_);
        return true;
    }
    char record_id[37]{};
    std::snprintf(record_id, sizeof(record_id), "%s", running->record_id);
    const app::FocusOutboxData previous = focus_outbox_;
    const bool saved = app::focus_outbox_checkpoint(focus_outbox_, record_id, duration_seconds) &&
        save_focus_outbox_locked();
    if (!saved) focus_outbox_ = previous;
    xSemaphoreGive(mutex_);
    return saved;
}

void DeviceApiProvider::copy_focus_recovery(app::FocusRecoveryInfo& output) const
{
    output = {};
    if (mutex_ == nullptr || xSemaphoreTake(mutex_, portMAX_DELAY) != pdTRUE) return;
    const auto* running = app::focus_outbox_running(focus_outbox_);
    if (focus_recovery_pending_ && running != nullptr) {
        output.required = true;
        output.checkpoint_seconds = running->checkpoint_seconds;
        std::snprintf(output.activity_code, sizeof(output.activity_code), "%s",
                      running->activity_code);
    }
    xSemaphoreGive(mutex_);
}

bool DeviceApiProvider::resolve_focus_recovery(bool resume, int64_t now_us)
{
    if (xSemaphoreTake(mutex_, portMAX_DELAY) != pdTRUE) return false;
    const auto* running = app::focus_outbox_running(focus_outbox_);
    if (!focus_recovery_pending_ || running == nullptr) {
        xSemaphoreGive(mutex_);
        return false;
    }
    char record_id[37]{};
    std::snprintf(record_id, sizeof(record_id), "%s", running->record_id);
    const std::uint32_t checkpoint = running->checkpoint_seconds;
    focus_recovery_pending_ = false;
    xSemaphoreGive(mutex_);
    if (resume) {
        ESP_LOGI(kTag, "FOCUS_RECOVERY decision=RESUME checkpoint=%lu",
                 static_cast<unsigned long>(checkpoint));
        return true;
    }
    // User explicitly ends the interrupted session. Only confirmed checkpoint
    // time is submitted; power-off time is never inferred.
    if (finish_focus(checkpoint, now_us)) return true;
    if (xSemaphoreTake(mutex_, portMAX_DELAY) == pdTRUE) {
        focus_recovery_pending_ = true;
        xSemaphoreGive(mutex_);
    }
    return false;
}

void DeviceApiProvider::request_sync(app::SyncTrigger trigger)
{
    if (task_ == nullptr) return;
    xTaskNotify(task_, kNotifySync, eSetBits);
    ESP_LOGI(kTag, "TERMINAL_SYNC_REQUEST trigger=%u", static_cast<unsigned>(trigger));
}

void DeviceApiProvider::set_online(bool online)
{
    if (mutex_ == nullptr || xSemaphoreTake(mutex_, portMAX_DELAY) != pdTRUE) return;
    if (online_ != online) {
        online_ = online;
        snapshot_.transport_online = online;
        if (!online && live_) {
            live_ = false;
            snapshot_.source = bootstrap_loaded_ ? app::SnapshotSource::kDeviceApiCached
                                                 : app::SnapshotSource::kDeviceApiWaiting;
        }
    }
    xSemaphoreGive(mutex_);
    if (online) request_sync(app::SyncTrigger::kConnectivityRestored);
}

void DeviceApiProvider::task_entry(void* context)
{
    static_cast<DeviceApiProvider*>(context)->task_loop();
}

bool DeviceApiProvider::load_settings()
{
    nvs_handle_t handle = 0;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &handle) != ESP_OK) {
        return false;
    }

    Settings loaded{};
    std::snprintf(loaded.base_url, sizeof(loaded.base_url), "%s", kOfficialApiBaseUrl);
    bool valid = copy_nvs_string(
        handle, "device_token", loaded.device_token, sizeof(loaded.device_token));
    nvs_close(handle);

    const std::size_t base_length = std::strlen(loaded.base_url);
    valid = valid && std::strncmp(loaded.base_url, "https://", 8U) == 0;
    if (valid && base_length > 8U && loaded.base_url[base_length - 1U] == '/') {
        loaded.base_url[base_length - 1U] = '\0';
    }
    if (!valid) return false;
    settings_ = loaded;
    return true;
}

bool DeviceApiProvider::load_cache()
{
    nvs_handle_t handle = 0;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &handle) != ESP_OK) return false;
    void* memory = heap_caps_calloc(
        1U, sizeof(CachedState), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (memory == nullptr) {
        memory = heap_caps_calloc(1U, sizeof(CachedState), MALLOC_CAP_8BIT);
    }
    std::unique_ptr<CachedState, decltype(&heap_caps_free)> cached(
        static_cast<CachedState*>(memory), heap_caps_free);
    if (cached == nullptr) {
        nvs_close(handle);
        ESP_LOGW(
            kTag,
            "TERMINAL_SYNC_CACHE_NO_MEMORY operation=read bytes=%u",
            static_cast<unsigned>(sizeof(CachedState)));
        return false;
    }
    std::size_t bytes = sizeof(*cached);
    const esp_err_t result = nvs_get_blob(handle, kSyncCacheKey, cached.get(), &bytes);
    nvs_close(handle);
    if (result != ESP_OK || bytes != sizeof(*cached) ||
        cached->magic != kCacheMagic || cached->version != kCacheVersion ||
        cached->current_slot < 0 || cached->current_slot >= static_cast<int>(kPlanCount) ||
        cached->checksum != fnv1a32(cached.get(), offsetof(CachedState, checksum))) {
        return false;
    }
    for (std::size_t index = 0; index < kPlanCount; ++index) {
        if (cached->plans[index].slot_order != static_cast<int>(index)) return false;
    }
    snapshot_ = cached->snapshot;
    snapshot_.source = app::SnapshotSource::kDeviceApiCached;
    snapshot_.transport_online = false;
    snapshot_.active_focus_available = false;
    snapshot_.active_focus_id = 0U;
    snapshot_.active_focus_version = 0;
    snapshot_.active_focus_activity_code[0] = '\0';
    snapshot_.active_focus_label[0] = '\0';
    snapshot_.active_focus_elapsed_seconds = 0U;
    std::memcpy(plans_, cached->plans, sizeof(plans_));
    std::snprintf(plans_version_, sizeof(plans_version_), "%s", cached->plans_version);
    etag_[0] = '\0';
    current_slot_ = cached->current_slot;
    completed_focus_seconds_ = cached->completed_focus_seconds;
    completed_count_ = cached->completed_count;
    streak_days_ = cached->streak_days;
    streak_days_known_ = cached->streak_days_known;
    weekly_completed_focus_seconds_ = cached->weekly_completed_focus_seconds;
    weekly_completed_count_ = cached->weekly_completed_count;
    weekly_elapsed_natural_days_ = cached->weekly_elapsed_natural_days;
    weekly_stats_available_ = cached->weekly_stats_available;
    bootstrap_loaded_ = true;
    live_ = false;
    ++revision_;
    return true;
}

void DeviceApiProvider::save_cache()
{
    void* memory = heap_caps_calloc(
        1U, sizeof(CachedState), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (memory == nullptr) {
        memory = heap_caps_calloc(1U, sizeof(CachedState), MALLOC_CAP_8BIT);
    }
    std::unique_ptr<CachedState, decltype(&heap_caps_free)> cached(
        static_cast<CachedState*>(memory), heap_caps_free);
    if (cached == nullptr) {
        ESP_LOGW(
            kTag,
            "TERMINAL_SYNC_CACHE_NO_MEMORY operation=write bytes=%u",
            static_cast<unsigned>(sizeof(CachedState)));
        return;
    }
    cached->magic = kCacheMagic;
    cached->version = kCacheVersion;
    // Copy shared state while holding the mutex, then release it before the
    // potentially slow flash erase/commit. UI snapshot reads must never wait
    // for NVS I/O performed by the background sync task.
    xSemaphoreTake(mutex_, portMAX_DELAY);
    cached->snapshot = snapshot_;
    std::memcpy(cached->plans, plans_, sizeof(plans_));
    std::snprintf(
        cached->plans_version, sizeof(cached->plans_version), "%s", plans_version_);
    cached->current_slot = current_slot_;
    cached->completed_focus_seconds = completed_focus_seconds_;
    cached->completed_count = completed_count_;
    cached->streak_days = streak_days_;
    cached->streak_days_known = streak_days_known_;
    cached->weekly_completed_focus_seconds = weekly_completed_focus_seconds_;
    cached->weekly_completed_count = weekly_completed_count_;
    cached->weekly_elapsed_natural_days = weekly_elapsed_natural_days_;
    cached->weekly_stats_available = weekly_stats_available_;
    xSemaphoreGive(mutex_);
    cached->checksum = fnv1a32(cached.get(), offsetof(CachedState, checksum));

    nvs_handle_t handle = 0;
    esp_err_t result = nvs_open(kNvsNamespace, NVS_READWRITE, &handle);
    if (result == ESP_OK) {
        // CachedState is large. Updating an NVS blob while the previous value still
        // occupies entries can require nearly twice its size and eventually starve
        // unrelated durable keys. It is a rebuildable cache, so remove only this key
        // before writing its complete replacement; never erase the NVS partition.
        result = erase_rebuildable_sync_cache(handle, "REFRESH")
            ? nvs_set_blob(handle, kSyncCacheKey, cached.get(), sizeof(*cached))
            : ESP_FAIL;
        if (result == ESP_OK) result = nvs_commit(handle);
        nvs_close(handle);
    }
    if (result != ESP_OK) {
        ESP_LOGW(kTag, "TERMINAL_SYNC_CACHE_WRITE_FAILED esp=%s", esp_err_to_name(result));
    }
}

bool DeviceApiProvider::http_get(
    const char* path,
    const char* if_none_match,
    char* response,
    std::size_t capacity,
    std::size_t& length,
    int& status,
    char* etag,
    std::size_t etag_capacity)
{
    HttpRequestGuard request_guard;
    if (!request_guard) {
        ESP_LOGE(kTag, "HTTP_REQUEST_GATE unavailable operation=GET");
        return false;
    }
    char url[256]{};
    if (std::snprintf(url, sizeof(url), "%s%s", settings_.base_url, path) >=
        static_cast<int>(sizeof(url))) {
        return false;
    }
    char authorization[208]{};
    if (std::snprintf(
            authorization, sizeof(authorization), "Device %s", settings_.device_token) >=
        static_cast<int>(sizeof(authorization))) {
        return false;
    }

    etag[0] = '\0';
    HttpCapture capture{make_bounded_http_capture(response, capacity), etag, etag_capacity};
    esp_http_client_config_t configuration{};
    configuration.url = url;
    configuration.event_handler = http_event_handler;
    configuration.user_data = &capture;
    configuration.crt_bundle_attach = esp_crt_bundle_attach;
    configuration.timeout_ms = 8000;
    configuration.buffer_size = 1024;
    configuration.buffer_size_tx = 1024;
    esp_http_client_handle_t client = esp_http_client_init(&configuration);
    if (client == nullptr) return false;

    esp_http_client_set_method(client, HTTP_METHOD_GET);
    esp_http_client_set_header(client, "Authorization", authorization);
    esp_http_client_set_header(client, "X-Spark-Firmware-Version", "H5-device-api-readonly");
    esp_http_client_set_header(client, "Accept", "application/json");
    if (if_none_match != nullptr && if_none_match[0] != '\0') {
        esp_http_client_set_header(client, "If-None-Match", if_none_match);
    }
    log_tls_heap_state(kTag, "before_perform");
    const esp_err_t error = esp_http_client_perform(client);
    log_tls_heap_state(kTag, "after_perform");
    status = error == ESP_OK ? esp_http_client_get_status_code(client) : 0;
    length = capture.body.length;
    esp_http_client_cleanup(client);
    log_tls_heap_state(kTag, "after_cleanup");
    std::memset(authorization, 0, sizeof(authorization));
    if (capture.body.error != HttpCaptureError::kNone) {
        ESP_LOGE(kTag, "HTTP_RESPONSE_REJECTED operation=GET path=%s bytes=%u capacity=%u error=%s",
                 path, static_cast<unsigned>(capture.body.length),
                 static_cast<unsigned>(capacity), http_capture_error_name(capture.body.error));
    }
    return error == ESP_OK && capture.body.error == HttpCaptureError::kNone;
}

bool DeviceApiProvider::http_post_json(
    const char* path,
    const char* json_body,
    char* response,
    std::size_t capacity,
    std::size_t& length,
    int& status)
{
    HttpRequestGuard request_guard;
    if (!request_guard) {
        ESP_LOGE(kTag, "HTTP_REQUEST_GATE unavailable operation=POST");
        return false;
    }
    char url[256]{};
    if (path == nullptr || json_body == nullptr ||
        std::snprintf(url, sizeof(url), "%s%s", settings_.base_url, path) >=
            static_cast<int>(sizeof(url))) {
        return false;
    }
    char authorization[208]{};
    if (std::snprintf(
            authorization, sizeof(authorization), "Device %s", settings_.device_token) >=
        static_cast<int>(sizeof(authorization))) {
        return false;
    }

    HttpCapture capture{make_bounded_http_capture(response, capacity), nullptr, 0U};
    esp_http_client_config_t configuration{};
    configuration.url = url;
    configuration.event_handler = http_event_handler;
    configuration.user_data = &capture;
    configuration.crt_bundle_attach = esp_crt_bundle_attach;
    configuration.timeout_ms = 10000;
    configuration.buffer_size = 1024;
    configuration.buffer_size_tx = 1024;
    esp_http_client_handle_t client = esp_http_client_init(&configuration);
    if (client == nullptr) return false;

    esp_http_client_set_method(client, HTTP_METHOD_POST);
    esp_http_client_set_header(client, "Authorization", authorization);
    esp_http_client_set_header(client, "X-Spark-Firmware-Version", "0.1.1");
    esp_http_client_set_header(client, "Accept", "application/json");
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_post_field(
        client, json_body, static_cast<int>(std::strlen(json_body)));
    log_tls_heap_state(kTag, "before_perform");
    const esp_err_t error = esp_http_client_perform(client);
    log_tls_heap_state(kTag, "after_perform");
    status = error == ESP_OK ? esp_http_client_get_status_code(client) : 0;
    length = capture.body.length;
    esp_http_client_cleanup(client);
    log_tls_heap_state(kTag, "after_cleanup");
    std::memset(authorization, 0, sizeof(authorization));
    if (capture.body.error != HttpCaptureError::kNone) {
        ESP_LOGE(kTag, "HTTP_RESPONSE_REJECTED operation=POST path=%s bytes=%u capacity=%u error=%s",
                 path, static_cast<unsigned>(capture.body.length),
                 static_cast<unsigned>(capacity), http_capture_error_name(capture.body.error));
    }
    return error == ESP_OK && capture.body.error == HttpCaptureError::kNone;
}

bool DeviceApiProvider::apply_focus_response(
    const char* json,
    std::size_t length,
    const char* request_id,
    std::uint64_t sequence_value,
    bool complete,
    const char* expected_status,
    std::uint64_t& focus_id,
    int& version)
{
    cJSON* root = cJSON_ParseWithLength(json, length);
    if (root == nullptr) return false;
    const cJSON* data = cJSON_GetObjectItemCaseSensitive(root, "data");
    const cJSON* id = cJSON_GetObjectItemCaseSensitive(data, "id");
    const cJSON* response_version = cJSON_GetObjectItemCaseSensitive(data, "version");
    const char* request_field = !complete
        ? "clientRequestId"
        : "completeClientRequestId";
    const char* sequence_field = !complete
        ? "startSequence"
        : "completeSequence";
    const cJSON* sequence = cJSON_GetObjectItemCaseSensitive(data, sequence_field);
    const bool valid = json_string_equals(root, "code", "OK") &&
        cJSON_IsObject(data) && cJSON_IsNumber(id) && id->valuedouble > 0 &&
        cJSON_IsNumber(response_version) && response_version->valueint >= 0 &&
        json_string_equals(data, "status", expected_status) &&
        json_string_equals(data, request_field, request_id) &&
        cJSON_IsNumber(sequence) &&
        sequence->valuedouble == static_cast<double>(sequence_value);
    if (valid) {
        focus_id = static_cast<std::uint64_t>(id->valuedouble);
        version = response_version->valueint;
    }
    cJSON_Delete(root);
    return valid;
}

bool DeviceApiProvider::process_focus_start(
    const app::FocusOutboxRecord& record,
    char* response,
    std::size_t capacity)
{
    char request[320]{};
    if (std::snprintf(
            request,
            sizeof(request),
            "{\"activityCode\":\"%s\",\"clientRequestId\":\"%s\","
            "\"sequence\":%llu,\"startedAt\":\"%s\"}",
            record.activity_code,
            record.record_id,
            static_cast<unsigned long long>(record.start_sequence),
            record.started_at) >= static_cast<int>(sizeof(request))) {
        return false;
    }
    std::size_t length = 0U;
    int status = 0;
    if (!http_post_json(
            "/api/device/focus/start", request, response, capacity, length, status)) {
        ESP_LOGE(kTag, "TERMINAL_SYNC_HTTP_FAILED stage=FOCUS_START");
        ESP_LOGE(kTag, "FOCUS_START_FAILED status=0 error=HTTP");
        mark_sync_failure(app::SyncFailure::kHttp);
        mark_transport_offline();
        return false;
    }
    if (status != 200) {
        log_focus_http_failure("FOCUS_START", status, response, length);
        ESP_LOGE(kTag, "FOCUS_START_FAILED status=%d error=BACKEND", status);
        mark_sync_failure(
            status == 401 ? app::SyncFailure::kDeviceAuth : app::SyncFailure::kBackend);
        return false;
    }
    std::uint64_t focus_id = 0U;
    int version = 0;
    if (!apply_focus_response(
            response, length, record.record_id, record.start_sequence, false,
            "RUNNING", focus_id, version)) {
        ESP_LOGE(kTag, "TERMINAL_SYNC_RESPONSE_INVALID stage=FOCUS_START");
        ESP_LOGE(kTag, "FOCUS_START_FAILED status=%d error=RESPONSE_CONTRACT", status);
        mark_sync_failure(app::SyncFailure::kResponseContract);
        return false;
    }
    xSemaphoreTake(mutex_, portMAX_DELAY);
    const app::FocusOutboxData previous_outbox = focus_outbox_;
    const bool acknowledged = app::focus_outbox_acknowledge_start(
        focus_outbox_, record.record_id, focus_id, version) && save_focus_outbox_locked();
    if (!acknowledged) {
        focus_outbox_ = previous_outbox;
        xSemaphoreGive(mutex_);
        ESP_LOGE(kTag, "FOCUS_START_ACK_PERSIST_FAILED recordId=%s", record.record_id);
        return false;
    }
    const std::uint64_t previous_fingerprint =
        app::terminal_snapshot_content_fingerprint(snapshot_);
    active_focus_id_ = focus_id;
    active_focus_version_ = version;
    snapshot_.active_focus_available = true;
    snapshot_.active_focus_id = focus_id;
    snapshot_.active_focus_version = version;
    std::snprintf(
        snapshot_.active_focus_activity_code,
        sizeof(snapshot_.active_focus_activity_code),
        "%s", record.activity_code);
    std::snprintf(
        snapshot_.active_focus_label,
        sizeof(snapshot_.active_focus_label),
        "%s", record.activity_code);
    snapshot_.active_focus_elapsed_seconds = 0U;
    const bool snapshot_changed = previous_fingerprint !=
        app::terminal_snapshot_content_fingerprint(snapshot_);
    if (snapshot_changed) ++revision_;
    snapshot_.revision = revision_;
    xSemaphoreGive(mutex_);
    ESP_LOGI(
        kTag,
        "FOCUS_START_SUCCESS sessionId=%llu startedAt=%s version=%d",
        static_cast<unsigned long long>(focus_id), record.started_at,
        version);
    return true;
}

bool DeviceApiProvider::process_focus_complete(
    const app::FocusOutboxRecord& record,
    char* response,
    std::size_t capacity)
{
    if (!record.start_acknowledged || record.server_focus_id == 0U) {
        ESP_LOGE(kTag, "TERMINAL_SYNC_FIELDS_INVALID stage=FOCUS_COMPLETE target=missing");
        ESP_LOGE(kTag, "FOCUS_COMPLETE_FAILED status=0 error=ACTIVE_SESSION_MISSING");
        mark_sync_failure(app::SyncFailure::kResponseContract);
        return false;
    }
    char path[96]{};
    char request[256]{};
    if (std::snprintf(
            path,
            sizeof(path),
            "/api/device/focus/%llu/complete",
            static_cast<unsigned long long>(record.server_focus_id)) >=
            static_cast<int>(sizeof(path)) ||
        std::snprintf(
            request,
            sizeof(request),
            "{\"clientRequestId\":\"%s\",\"sequence\":%llu,"
            "\"endedAt\":\"%s\",\"durationSeconds\":%lu,\"version\":%d}",
            record.complete_request_id,
            static_cast<unsigned long long>(record.complete_sequence),
            record.ended_at,
            static_cast<unsigned long>(record.duration_seconds),
            static_cast<int>(record.server_version)) >= static_cast<int>(sizeof(request))) {
        return false;
    }
    std::size_t length = 0U;
    int status = 0;
    if (!http_post_json(path, request, response, capacity, length, status)) {
        ESP_LOGE(kTag, "TERMINAL_SYNC_HTTP_FAILED stage=FOCUS_COMPLETE");
        ESP_LOGE(kTag, "FOCUS_COMPLETE_FAILED status=0 error=HTTP");
        mark_sync_failure(app::SyncFailure::kHttp);
        mark_transport_offline();
        return false;
    }
    if (status != 200) {
        log_focus_http_failure("FOCUS_COMPLETE", status, response, length);
        ESP_LOGE(kTag, "FOCUS_COMPLETE_FAILED status=%d error=BACKEND", status);
        mark_sync_failure(
            status == 401 ? app::SyncFailure::kDeviceAuth : app::SyncFailure::kBackend);
        return false;
    }
    std::uint64_t focus_id = 0U;
    int version = 0;
    if (!apply_focus_response(
            response, length, record.complete_request_id, record.complete_sequence, true,
            "COMPLETED", focus_id, version) ||
        focus_id != record.server_focus_id) {
        ESP_LOGE(kTag, "TERMINAL_SYNC_RESPONSE_INVALID stage=FOCUS_COMPLETE");
        ESP_LOGE(kTag, "FOCUS_COMPLETE_FAILED status=%d error=RESPONSE_CONTRACT", status);
        mark_sync_failure(app::SyncFailure::kResponseContract);
        return false;
    }
    cJSON* completed_root = cJSON_ParseWithLength(response, length);
    const cJSON* completed_data = completed_root == nullptr ? nullptr
        : cJSON_GetObjectItemCaseSensitive(completed_root, "data");
    const cJSON* completed_seconds = cJSON_IsObject(completed_data)
        ? cJSON_GetObjectItemCaseSensitive(completed_data, "durationSeconds")
        : nullptr;
    const int duration_seconds = cJSON_IsNumber(completed_seconds)
        ? completed_seconds->valueint : -1;
    if (xSemaphoreTake(mutex_, portMAX_DELAY) != pdTRUE) {
        if (completed_root != nullptr) cJSON_Delete(completed_root);
        return false;
    }
    const app::FocusOutboxData previous_outbox = focus_outbox_;
    const bool removed = app::focus_outbox_remove(focus_outbox_, record.record_id) &&
        save_focus_outbox_locked();
    if (!removed) focus_outbox_ = previous_outbox;
    if (removed) {
        active_focus_id_ = 0U;
        active_focus_version_ = version;
    }
    xSemaphoreGive(mutex_);
    if (!removed) {
        if (completed_root != nullptr) cJSON_Delete(completed_root);
        ESP_LOGE(kTag, "FOCUS_COMPLETE_ACK_PERSIST_FAILED recordId=%s", record.record_id);
        return false;
    }
    ESP_LOGI(
        kTag,
        "FOCUS_COMPLETE_SUCCESS sessionId=%llu completedSeconds=%d sequence=%llu",
        static_cast<unsigned long long>(focus_id), duration_seconds,
        static_cast<unsigned long long>(record.complete_sequence));
    if (completed_root != nullptr) cJSON_Delete(completed_root);
    return true;
}

bool DeviceApiProvider::process_focus_outbox(char* response, std::size_t capacity)
{
    while (true) {
        if (xSemaphoreTake(mutex_, portMAX_DELAY) != pdTRUE) return false;
        std::size_t index = 0U;
        const app::FocusSyncAction action = focus_recovery_pending_
            ? app::FocusSyncAction::kNone
            : app::focus_outbox_next_action(focus_outbox_, index);
        app::FocusOutboxRecord record{};
        if (action != app::FocusSyncAction::kNone) record = focus_outbox_.records[index];
        xSemaphoreGive(mutex_);
        if (action == app::FocusSyncAction::kNone) return true;
        const bool success = action == app::FocusSyncAction::kStart
            ? process_focus_start(record, response, capacity)
            : process_focus_complete(record, response, capacity);
        if (!success) return false;
    }
}

bool DeviceApiProvider::fetch_bootstrap(char* response, std::size_t capacity)
{
    std::size_t length = 0;
    int status = 0;
    char response_etag[80]{};
    if (!http_get(
            "/api/device/bootstrap",
            nullptr,
            response,
            capacity,
            length,
            status,
            response_etag,
            sizeof(response_etag))) {
        ESP_LOGW(kTag, "bootstrap transport failure");
        mark_sync_failure(app::SyncFailure::kHttp);
        return false;
    }
    if (status != 200) {
        ESP_LOGW(kTag, "bootstrap status failure status=%d", status);
        mark_sync_failure(
            status == 401 ? app::SyncFailure::kDeviceAuth : app::SyncFailure::kBackend);
        return false;
    }
    if (!apply_bootstrap(response, length, response_etag)) {
        mark_sync_failure(app::SyncFailure::kResponseContract);
        return false;
    }
    return true;
}

bool DeviceApiProvider::fetch_dashboard(char* response, std::size_t capacity)
{
    std::size_t length = 0;
    int status = 0;
    char response_etag[80]{};
    if (!http_get(
            "/api/device/dashboard",
            etag_,
            response,
            capacity,
            length,
            status,
            response_etag,
            sizeof(response_etag))) {
        ESP_LOGW(kTag, "dashboard transport failure");
        mark_sync_failure(app::SyncFailure::kHttp);
        return false;
    }
    if (status == 304) {
        mark_live();
        return true;
    }
    if (status != 200) {
        ESP_LOGW(kTag, "dashboard status failure status=%d", status);
        mark_sync_failure(
            status == 401 ? app::SyncFailure::kDeviceAuth : app::SyncFailure::kBackend);
        return false;
    }
    bool plans_changed = false;
    if (!apply_dashboard(response, length, response_etag, plans_changed)) {
        mark_sync_failure(app::SyncFailure::kResponseContract);
        return false;
    }
    return !plans_changed || fetch_bootstrap(response, capacity);
}

bool DeviceApiProvider::apply_bootstrap(
    const char* json,
    std::size_t length,
    const char* response_etag)
{
    cJSON* root = cJSON_ParseWithLength(json, length);
    if (root == nullptr) return false;
    const cJSON* code = cJSON_GetObjectItemCaseSensitive(root, "code");
    const cJSON* data = cJSON_GetObjectItemCaseSensitive(root, "data");
    char api_version[24]{};
    char server_time[40]{};
    char plans_version[40]{};
    std::unique_ptr<ApiPlan, decltype(&heap_caps_free)> parsed_plans(
        static_cast<ApiPlan*>(heap_caps_calloc(
            kPlanCount, sizeof(ApiPlan), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)),
        heap_caps_free);
    if (parsed_plans == nullptr) {
        cJSON_Delete(root);
        ESP_LOGE(kTag, "bootstrap plan parse PSRAM allocation failed");
        return false;
    }
    bool valid = cJSON_IsString(code) && std::strcmp(code->valuestring, "OK") == 0 &&
                 cJSON_IsObject(data) &&
                 copy_json_string(data, "apiVersion", api_version, sizeof(api_version)) &&
                 std::strcmp(api_version, "device-v1") == 0 &&
                 copy_json_string(data, "serverTime", server_time, sizeof(server_time)) &&
                 copy_json_string(data, "plansVersion", plans_version, sizeof(plans_version));

    const cJSON* catalog = cJSON_GetObjectItemCaseSensitive(data, "catalog");
    const cJSON* catalog_version =
        cJSON_GetObjectItemCaseSensitive(catalog, "catalogVersion");
    const cJSON* subjects = cJSON_GetObjectItemCaseSensitive(catalog, "subjects");
    valid = valid && cJSON_IsObject(catalog) && cJSON_IsNumber(catalog_version) &&
            catalog_version->valueint == kSupportedCatalogVersion &&
            cJSON_IsArray(subjects) && cJSON_GetArraySize(subjects) == 5;

    const cJSON* plans = cJSON_GetObjectItemCaseSensitive(data, "plans");
    valid = valid && cJSON_IsArray(plans) && cJSON_GetArraySize(plans) == 12;
    bool seen[kPlanCount]{};
    if (valid) {
        const cJSON* item = nullptr;
        cJSON_ArrayForEach(item, plans) {
            ApiPlan plan{};
            if (!parse_plan(item, plan) || seen[plan.slot_order]) {
                valid = false;
                break;
            }
            seen[plan.slot_order] = true;
            parsed_plans.get()[plan.slot_order] = plan;
        }
    }

    const cJSON* statistics = cJSON_GetObjectItemCaseSensitive(data, "todayStats");
    const cJSON* seconds = cJSON_GetObjectItemCaseSensitive(statistics, "completedFocusSeconds");
    const cJSON* count = cJSON_GetObjectItemCaseSensitive(statistics, "completedCount");
    const cJSON* streak = cJSON_GetObjectItemCaseSensitive(statistics, "streakDays");
    valid = valid && cJSON_IsObject(statistics) && cJSON_IsNumber(seconds) &&
            seconds->valuedouble >= 0 && cJSON_IsNumber(count) && count->valuedouble >= 0 &&
            (cJSON_IsNull(streak) || cJSON_IsNumber(streak));
    app::WeeklyStatsValues weekly_stats{};
    const bool weekly_stats_available = parse_weekly_stats(data, weekly_stats);
    const int64_t clock_anchor_us = esp_timer_get_time();
    app::LocalClock parsed_clock;
    valid = valid && parsed_clock.set_server_time(server_time, clock_anchor_us);
    ParsedActiveFocus active_focus{};
    valid = valid && parse_active_focus(
        data, parsed_clock, clock_anchor_us, active_focus);
    if (!valid) {
        cJSON_Delete(root);
        ESP_LOGE(kTag, "bootstrap contract validation failed");
        return false;
    }

    xSemaphoreTake(mutex_, portMAX_DELAY);
    const std::uint32_t ready_revision = revision_;
    xSemaphoreGive(mutex_);
    ESP_LOGI(
        kTag,
        "SYNC_HOME_PHASE phase=BOOTSTRAP_READY revision=%lu",
        static_cast<unsigned long>(ready_revision));
    const int parsed_current_slot =
        current_slot_from_hour(parsed_clock.shanghai_hour_at(clock_anchor_us));
    std::unique_ptr<app::TerminalSnapshot, decltype(&heap_caps_free)> candidate_storage(
        static_cast<app::TerminalSnapshot*>(heap_caps_malloc(
            sizeof(app::TerminalSnapshot), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)),
        heap_caps_free);
    if (candidate_storage == nullptr) {
        cJSON_Delete(root);
        ESP_LOGE(kTag, "bootstrap candidate snapshot PSRAM allocation failed");
        return false;
    }
    xSemaphoreTake(mutex_, portMAX_DELAY);
    *candidate_storage = snapshot_;
    app::TerminalSnapshot& candidate = *candidate_storage;
    parsed_clock.refresh(
        clock_anchor_us,
        candidate.date_and_weekday,
        sizeof(candidate.date_and_weekday),
        candidate.time,
        sizeof(candidate.time));
    std::memcpy(candidate.business_date, server_time, 10U);
    candidate.business_date[10] = '\0';
    candidate.active_focus_available = active_focus.available;
    candidate.active_focus_id = active_focus.id;
    candidate.active_focus_version = active_focus.version;
    std::snprintf(candidate.active_focus_activity_code,
                  sizeof(candidate.active_focus_activity_code), "%s",
                  active_focus.activity_code);
    std::snprintf(candidate.active_focus_label,
                  sizeof(candidate.active_focus_label), "%s", active_focus.label);
    candidate.active_focus_elapsed_seconds = active_focus.elapsed_seconds;
    app::rebuild_business_snapshot(
        candidate,
        parsed_plans.get(),
        kPlanCount,
        parsed_current_slot,
        static_cast<uint32_t>(seconds->valuedouble),
        static_cast<uint32_t>(count->valuedouble),
        cJSON_IsNumber(streak) ? static_cast<uint32_t>(streak->valuedouble) : 0U,
        cJSON_IsNumber(streak),
        true,
        weekly_stats.completed_focus_seconds,
        weekly_stats.completed_count,
        weekly_stats.elapsed_natural_days,
        weekly_stats_available,
        true,
        true);
    candidate.sync_failure = app::SyncFailure::kNone;
    std::snprintf(
        candidate.plans_version, sizeof(candidate.plans_version), "%s", plans_version);
    // All parsing and framebuffer-visible model construction is complete.
    // Publish the candidate and its backing plan state as one mutex-protected
    // transaction; readers see either the previous complete state or this one.
    std::memcpy(plans_, parsed_plans.get(), sizeof(plans_));
    std::snprintf(plans_version_, sizeof(plans_version_), "%s", plans_version);
    std::snprintf(etag_, sizeof(etag_), "%s", response_etag == nullptr ? "" : response_etag);
    clock_ = parsed_clock;
    current_slot_ = parsed_current_slot;
    completed_focus_seconds_ = static_cast<uint32_t>(seconds->valuedouble);
    completed_count_ = static_cast<uint32_t>(count->valuedouble);
    streak_days_known_ = cJSON_IsNumber(streak);
    streak_days_ = streak_days_known_ ? static_cast<uint32_t>(streak->valuedouble) : 0U;
    weekly_completed_focus_seconds_ = weekly_stats.completed_focus_seconds;
    weekly_completed_count_ = weekly_stats.completed_count;
    weekly_elapsed_natural_days_ = weekly_stats.elapsed_natural_days;
    weekly_stats_available_ = weekly_stats_available;
    active_focus_id_ = active_focus.id;
    active_focus_version_ = active_focus.version;
    bootstrap_loaded_ = true;
    live_ = true;
    online_ = true;
    const bool snapshot_changed = app::apply_complete_terminal_snapshot(
        snapshot_, candidate, revision_);
    const std::uint32_t applied_revision = revision_;
    const bool slot_valid = snapshot_.current_plan_time_range[0] != '\0';
    const bool has_task = snapshot_.current_plan_title[0] != '\0' &&
        std::strcmp(snapshot_.current_plan_title, "暂无") != 0;
    const std::size_t task_bytes = std::strlen(snapshot_.current_plan_title);
    char slot_start[9]{};
    char slot_end[9]{};
    std::snprintf(slot_start, sizeof(slot_start), "%s", plans_[current_slot_].start);
    std::snprintf(slot_end, sizeof(slot_end), "%s", plans_[current_slot_].end);
    xSemaphoreGive(mutex_);
    if (snapshot_changed) save_cache();
    cJSON_Delete(root);
    ESP_LOGI(
        kTag,
        "bootstrap applied: plans=12 catalogVersion=2 auth=Device snapshotChanged=%s weeklyStats=%s",
        snapshot_changed ? "true" : "false",
        weekly_stats_available ? "available" : "unavailable");
    ESP_LOGI(
        kTag,
        "HOME_SNAPSHOT_APPLY revision=%lu plansVersion=%s slotStart=%s slotEnd=%s hasTask=%s taskBytes=%u",
        static_cast<unsigned long>(applied_revision),
        plans_version,
        slot_start,
        slot_end,
        has_task ? "true" : "false",
        static_cast<unsigned>(task_bytes));
    ESP_LOGI(
        kTag,
        "SYNC_HOME_PHASE phase=APPLY revision=%lu slotValid=%s",
        static_cast<unsigned long>(applied_revision),
        slot_valid ? "true" : "false");
    return true;
}

bool DeviceApiProvider::apply_dashboard(
    const char* json,
    std::size_t length,
    const char* response_etag,
    bool& plans_changed)
{
    plans_changed = false;
    cJSON* root = cJSON_ParseWithLength(json, length);
    if (root == nullptr) return false;
    const cJSON* code = cJSON_GetObjectItemCaseSensitive(root, "code");
    const cJSON* data = cJSON_GetObjectItemCaseSensitive(root, "data");
    char api_version[24]{};
    char server_time[40]{};
    char plans_version[40]{};
    ApiPlan current_plan{};
    bool valid = cJSON_IsString(code) && std::strcmp(code->valuestring, "OK") == 0 &&
                 cJSON_IsObject(data) &&
                 copy_json_string(data, "apiVersion", api_version, sizeof(api_version)) &&
                 std::strcmp(api_version, "device-v1") == 0 &&
                 copy_json_string(data, "serverTime", server_time, sizeof(server_time)) &&
                 copy_json_string(data, "plansVersion", plans_version, sizeof(plans_version)) &&
                 parse_plan(cJSON_GetObjectItemCaseSensitive(data, "currentPlan"), current_plan);
    const cJSON* statistics = cJSON_GetObjectItemCaseSensitive(data, "todayStats");
    const cJSON* seconds = cJSON_GetObjectItemCaseSensitive(statistics, "completedFocusSeconds");
    const cJSON* count = cJSON_GetObjectItemCaseSensitive(statistics, "completedCount");
    const cJSON* streak = cJSON_GetObjectItemCaseSensitive(statistics, "streakDays");
    valid = valid && cJSON_IsObject(statistics) && cJSON_IsNumber(seconds) &&
            cJSON_IsNumber(count) && (cJSON_IsNull(streak) || cJSON_IsNumber(streak));
    app::WeeklyStatsValues weekly_stats{};
    const bool weekly_stats_available = parse_weekly_stats(data, weekly_stats);
    const int64_t clock_anchor_us = esp_timer_get_time();
    app::LocalClock parsed_clock;
    valid = valid && parsed_clock.set_server_time(server_time, clock_anchor_us);
    ParsedActiveFocus active_focus{};
    valid = valid && parse_active_focus(
        data, parsed_clock, clock_anchor_us, active_focus);
    if (!valid) {
        cJSON_Delete(root);
        ESP_LOGE(kTag, "dashboard contract validation failed");
        return false;
    }

    xSemaphoreTake(mutex_, portMAX_DELAY);
    plans_changed = std::strcmp(plans_version_, plans_version) != 0;
    const std::uint32_t dashboard_revision = revision_;
    xSemaphoreGive(mutex_);
    ESP_LOGI(
        kTag,
        "SYNC_HOME_PHASE phase=DASHBOARD_READY revision=%lu plansChanged=%s",
        static_cast<unsigned long>(dashboard_revision),
        plans_changed ? "true" : "false");
    if (plans_changed) {
        // Dashboard and bootstrap form one schedule transaction. Keep the old
        // complete snapshot visible until all 12 plans have been validated.
        cJSON_Delete(root);
        return true;
    }

    xSemaphoreTake(mutex_, portMAX_DELAY);
    const std::uint64_t previous_fingerprint =
        app::terminal_snapshot_content_fingerprint(snapshot_);
    current_slot_ = current_plan.slot_order;
    plans_[current_slot_] = current_plan;
    completed_focus_seconds_ = static_cast<uint32_t>(std::max(0.0, seconds->valuedouble));
    completed_count_ = static_cast<uint32_t>(std::max(0.0, count->valuedouble));
    streak_days_known_ = cJSON_IsNumber(streak);
    streak_days_ = streak_days_known_
                       ? static_cast<uint32_t>(std::max(0.0, streak->valuedouble))
                       : 0U;
    weekly_completed_focus_seconds_ = weekly_stats.completed_focus_seconds;
    weekly_completed_count_ = weekly_stats.completed_count;
    weekly_elapsed_natural_days_ = weekly_stats.elapsed_natural_days;
    weekly_stats_available_ = weekly_stats_available;
    snapshot_.active_focus_available = active_focus.available;
    snapshot_.active_focus_id = active_focus.id;
    snapshot_.active_focus_version = active_focus.version;
    std::snprintf(snapshot_.active_focus_activity_code,
                  sizeof(snapshot_.active_focus_activity_code), "%s",
                  active_focus.activity_code);
    std::snprintf(snapshot_.active_focus_label,
                  sizeof(snapshot_.active_focus_label), "%s", active_focus.label);
    snapshot_.active_focus_elapsed_seconds = active_focus.elapsed_seconds;
    active_focus_id_ = active_focus.id;
    active_focus_version_ = active_focus.version;
    std::snprintf(etag_, sizeof(etag_), "%s", response_etag == nullptr ? "" : response_etag);
    clock_ = parsed_clock;
    live_ = true;
    online_ = true;
    rebuild_snapshot_locked();
    snapshot_.sync_failure = app::SyncFailure::kNone;
    const bool snapshot_changed = previous_fingerprint !=
        app::terminal_snapshot_content_fingerprint(snapshot_);
    if (snapshot_changed) ++revision_;
    snapshot_.revision = revision_;
    const std::uint32_t applied_revision = revision_;
    const bool slot_valid = snapshot_.current_plan_time_range[0] != '\0';
    xSemaphoreGive(mutex_);
    if (snapshot_changed) save_cache();
    cJSON_Delete(root);
    ESP_LOGI(
        kTag,
        "dashboard applied: plansChanged=%s snapshotChanged=%s weeklyStats=%s",
        plans_changed ? "true" : "false",
        snapshot_changed ? "true" : "false",
        weekly_stats_available ? "available" : "unavailable");
    if (snapshot_changed) {
        ESP_LOGI(
            kTag,
            "SYNC_HOME_PHASE phase=APPLY revision=%lu slotValid=%s",
            static_cast<unsigned long>(applied_revision),
            slot_valid ? "true" : "false");
    }
    return true;
}

void DeviceApiProvider::rebuild_snapshot_locked()
{
    const int64_t now_us = esp_timer_get_time();
    clock_.refresh(
        now_us,
        snapshot_.date_and_weekday,
        sizeof(snapshot_.date_and_weekday),
        snapshot_.time,
        sizeof(snapshot_.time));
    char iso8601[32]{};
    if (clock_.format_iso8601(now_us, iso8601, sizeof(iso8601))) {
        std::memcpy(snapshot_.business_date, iso8601, 10U);
        snapshot_.business_date[10] = '\0';
    }

    app::rebuild_business_snapshot(
        snapshot_,
        plans_,
        kPlanCount,
        current_slot_,
        completed_focus_seconds_,
        completed_count_,
        streak_days_,
        streak_days_known_,
        bootstrap_loaded_,
        weekly_completed_focus_seconds_,
        weekly_completed_count_,
        weekly_elapsed_natural_days_,
        weekly_stats_available_,
        live_,
        online_);
    if (live_) snapshot_.sync_failure = app::SyncFailure::kNone;
}

void DeviceApiProvider::mark_sync_failure(app::SyncFailure failure)
{
    xSemaphoreTake(mutex_, portMAX_DELAY);
    live_ = false;
    snapshot_.source = bootstrap_loaded_ ? app::SnapshotSource::kDeviceApiCached
                                         : app::SnapshotSource::kDeviceApiWaiting;
    snapshot_.sync_failure = failure;
    snapshot_.transport_online = online_;
    xSemaphoreGive(mutex_);
}

void DeviceApiProvider::mark_transport_offline()
{
    xSemaphoreTake(mutex_, portMAX_DELAY);
    live_ = false;
    snapshot_.source = bootstrap_loaded_ ? app::SnapshotSource::kDeviceApiCached
                                         : app::SnapshotSource::kDeviceApiWaiting;
    if (snapshot_.sync_failure == app::SyncFailure::kNone) {
        snapshot_.sync_failure = app::SyncFailure::kHttp;
    }
    snapshot_.transport_online = online_;
    xSemaphoreGive(mutex_);
}

void DeviceApiProvider::mark_live()
{
    xSemaphoreTake(mutex_, portMAX_DELAY);
    if (!live_ || snapshot_.sync_failure != app::SyncFailure::kNone) {
        live_ = true;
        online_ = true;
        snapshot_.source = app::SnapshotSource::kDeviceApiLive;
        snapshot_.transport_online = true;
        snapshot_.sync_failure = app::SyncFailure::kNone;
    }
    xSemaphoreGive(mutex_);
}

[[noreturn]] void DeviceApiProvider::task_loop()
{
    char* response = static_cast<char*>(
        heap_caps_malloc(kResponseCapacity, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (response == nullptr) {
        response = static_cast<char*>(heap_caps_malloc(kResponseCapacity, MALLOC_CAP_8BIT));
    }
    if (response == nullptr) {
        ESP_LOGE(kTag, "Unable to allocate bounded HTTP response buffer");
        vTaskDelete(nullptr);
        while (true) {
            vTaskDelay(portMAX_DELAY);
        }
    }

    while (true) {
        std::uint32_t notifications = 0U;
        xTaskNotifyWait(0U, UINT32_MAX, &notifications, portMAX_DELAY);
        (void)notifications;

        const int64_t sync_started_us = esp_timer_get_time();
        sync_in_progress_.store(true, std::memory_order_relaxed);
        xSemaphoreTake(mutex_, portMAX_DELAY);
        const bool online = online_;
        const bool fetching_bootstrap = !bootstrap_loaded_;
        const std::uint32_t start_revision = revision_;
        xSemaphoreGive(mutex_);
        ESP_LOGI(
            kTag,
            "SYNC_START timestamp=%lld source=%s",
            static_cast<long long>(sync_started_us / 1000LL),
            fetching_bootstrap ? "bootstrap" : "dashboard");
        ESP_LOGI(
            kTag,
            "SYNC_HOME_PHASE phase=START revision=%lu",
            static_cast<unsigned long>(start_revision));
        const auto finish_sync = [&](const char* result) {
            const int64_t sync_done_us = esp_timer_get_time();
            sync_in_progress_.store(false, std::memory_order_relaxed);
            ESP_LOGI(
                kTag,
                "SYNC_DONE timestamp=%lld durationMs=%lld result=%s",
                static_cast<long long>(sync_done_us / 1000LL),
                static_cast<long long>((sync_done_us - sync_started_us) / 1000LL),
                result);
        };
        if (!online) {
            mark_transport_offline();
            finish_sync("OFFLINE");
            continue;
        }
        if (!load_settings()) {
            ESP_LOGE(kTag, "TERMINAL_SYNC_DEVICE_AUTH_FAILED reason=token_unavailable");
            mark_transport_offline();
            finish_sync("AUTH_UNAVAILABLE");
            continue;
        }
        if (!process_focus_outbox(response, kResponseCapacity)) {
            finish_sync("FOCUS_WRITE_FAILED");
            const std::uint32_t delay_ms = focus_retry_delay_ms_;
            focus_retry_delay_ms_ = std::min<std::uint32_t>(focus_retry_delay_ms_ * 2U, 300000U);
            ESP_LOGW(kTag, "FOCUS_RETRY_BACKOFF delayMs=%lu",
                     static_cast<unsigned long>(delay_ms));
            vTaskDelay(pdMS_TO_TICKS(delay_ms));
            xTaskNotify(task_, kNotifyFocus, eSetBits);
            continue;
        }
        focus_retry_delay_ms_ = 5000U;

        const bool success = bootstrap_loaded_
            ? fetch_dashboard(response, kResponseCapacity)
            : fetch_bootstrap(response, kResponseCapacity);
        if (!success) {
            mark_transport_offline();
        } else {
            ESP_LOGI(
                kTag,
                "TERMINAL_SYNC_SUCCESS source=%s stack_hwm=%u",
                fetching_bootstrap ? "bootstrap" : "dashboard",
                static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
        }
        finish_sync(success ? "SUCCESS" : "FAILED");
    }
}

}  // namespace spark::network
