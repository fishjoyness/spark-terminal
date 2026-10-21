#include "network/device_voice_client.h"
#include "network/tls_heap_diagnostics.h"
#include "network/device_voice_contract.h"
#include "connectivity/terminal_connectivity.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"

namespace spark::network {
namespace {

constexpr char kTag[] = "spark_voice_http";
constexpr char kContractVersion[] = "device-voice-v1";
constexpr char kFixtureMode[] = "AI_TEXT_ONLY";
constexpr char kVoiceMode[] = "AI_VOICE";
constexpr char kResponseAudioContentType[] =
    "audio/pcm;rate=24000;channels=1;format=s16le";
constexpr std::uint32_t kResponseAudioSampleRate = 24000U;
constexpr std::int64_t kSessionSafetyTtlUs = 170LL * 1000LL * 1000LL;

class JsonOwner {
public:
    explicit JsonOwner(cJSON* value) : value_(value) {}
    ~JsonOwner() { cJSON_Delete(value_); }
    cJSON* get() const { return value_; }

    JsonOwner(const JsonOwner&) = delete;
    JsonOwner& operator=(const JsonOwner&) = delete;

private:
    cJSON* value_;
};

const cJSON* json_item(const cJSON* object, const char* name)
{
    return cJSON_IsObject(object)
        ? cJSON_GetObjectItemCaseSensitive(object, name)
        : nullptr;
}

bool json_string_equals(const cJSON* object, const char* name, const char* expected)
{
    const cJSON* item = json_item(object, name);
    return cJSON_IsString(item) && item->valuestring != nullptr &&
           std::strcmp(item->valuestring, expected) == 0;
}

bool copy_json_string(
    const cJSON* object,
    const char* name,
    char* output,
    std::size_t output_size,
    bool required = true)
{
    if (output == nullptr || output_size == 0U) return false;
    output[0] = '\0';
    const cJSON* item = json_item(object, name);
    if (!cJSON_IsString(item) || item->valuestring == nullptr) return !required;
    const std::size_t bytes = std::strlen(item->valuestring);
    if (bytes + 1U > output_size) return false;
    std::memcpy(output, item->valuestring, bytes + 1U);
    return true;
}

std::size_t utf8_codepoint_count(const char* value, bool& valid)
{
    valid = value != nullptr;
    if (value == nullptr) return 0U;
    std::size_t count = 0U;
    const auto* cursor = reinterpret_cast<const unsigned char*>(value);
    while (*cursor != 0U) {
        std::size_t bytes = 0U;
        if ((*cursor & 0x80U) == 0U) bytes = 1U;
        else if ((*cursor & 0xE0U) == 0xC0U) bytes = 2U;
        else if ((*cursor & 0xF0U) == 0xE0U) bytes = 3U;
        else if ((*cursor & 0xF8U) == 0xF0U) bytes = 4U;
        else {
            valid = false;
            return count;
        }
        for (std::size_t index = 1U; index < bytes; ++index) {
            if (cursor[index] == 0U || (cursor[index] & 0xC0U) != 0x80U) {
                valid = false;
                return count;
            }
        }
        cursor += bytes;
        ++count;
    }
    return count;
}

std::size_t utf8_prefix_bytes(const char* value, std::size_t maximum_bytes)
{
    if (value == nullptr) return 0U;
    const std::size_t bytes = std::strlen(value);
    if (bytes <= maximum_bytes) return bytes;
    std::size_t prefix = maximum_bytes;
    while (prefix > 0U &&
           (static_cast<unsigned char>(value[prefix]) & 0xC0U) == 0x80U) {
        --prefix;
    }
    return prefix;
}

bool allocate_response_text(const cJSON* data, VoiceWorkerResult& result)
{
    const cJSON* text = json_item(data, "text");
    if (!cJSON_IsString(text) || text->valuestring == nullptr) return false;

    bool valid_utf8 = false;
    const std::size_t original_codepoints =
        utf8_codepoint_count(text->valuestring, valid_utf8);
    if (!valid_utf8) return false;

    result.text_received_bytes = std::strlen(text->valuestring);
    result.text_stored_bytes = utf8_prefix_bytes(
        text->valuestring, kVoiceResponseTextMaximumBytes);
    result.text_truncated = result.text_stored_bytes < result.text_received_bytes;
    result.text = static_cast<char*>(heap_caps_malloc(
        result.text_stored_bytes + 1U, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (result.text == nullptr) return false;
    std::memcpy(result.text, text->valuestring, result.text_stored_bytes);
    result.text[result.text_stored_bytes] = '\0';
    bool stored_valid_utf8 = false;
    result.text_codepoints = utf8_codepoint_count(result.text, stored_valid_utf8);
    if (!stored_valid_utf8) return false;

    ESP_LOGI(
        kTag,
        "VOICE_TEXT_STORAGE receivedBytes=%u storedBytes=%u utf8Codepoints=%u truncated=%s",
        static_cast<unsigned>(result.text_received_bytes),
        static_cast<unsigned>(result.text_stored_bytes),
        static_cast<unsigned>(result.text_codepoints),
        result.text_truncated ? "true" : "false");
    if (result.text_truncated) {
        ESP_LOGW(
            kTag,
            "VOICE_TEXT_TRUNCATED originalBytes=%u storedBytes=%u originalCodepoints=%u",
            static_cast<unsigned>(result.text_received_bytes),
            static_cast<unsigned>(result.text_stored_bytes),
            static_cast<unsigned>(original_codepoints));
    }
    return true;
}

bool parse_device_command(const cJSON* data, VoiceDeviceCommand& output)
{
    output = {};
    const cJSON* command = json_item(data, "deviceCommand");
    if (command == nullptr || cJSON_IsNull(command)) return true;
    if (!cJSON_IsObject(command)) return false;
    char type[24]{};
    if (!copy_json_string(command, "type", type, sizeof(type))) return false;
    if (std::strcmp(type, "START_TIMER") == 0) {
        const cJSON* minutes = json_item(command, "timerMinutes");
        if (!cJSON_IsNumber(minutes) || minutes->valuedouble < 1 ||
            minutes->valuedouble > 180 ||
            minutes->valuedouble != static_cast<int>(minutes->valuedouble)) return false;
        output.type = VoiceDeviceCommandType::kStartTimer;
        output.timer_minutes = static_cast<std::uint16_t>(minutes->valueint);
        return true;
    }
    if (std::strcmp(type, "START_FOCUS") == 0) {
        output.type = VoiceDeviceCommandType::kStartFocus;
        return copy_json_string(
                   command, "subjectCode", output.subject_code,
                   sizeof(output.subject_code)) &&
               copy_json_string(
                   command, "activityCode", output.activity_code,
                   sizeof(output.activity_code));
    }
    if (std::strcmp(type, "STOP_FOCUS") == 0) {
        output.type = VoiceDeviceCommandType::kStopFocus;
        return true;
    }
    if (std::strcmp(type, "SET_ALARM") == 0 ||
        std::strcmp(type, "CANCEL_ALARM") == 0) {
        output.type = std::strcmp(type, "SET_ALARM") == 0
            ? VoiceDeviceCommandType::kSetAlarm
            : VoiceDeviceCommandType::kCancelAlarm;
        const cJSON* mask = json_item(command, "alarmWeekdayMask");
        if (cJSON_IsNumber(mask)) {
            if (mask->valueint < 0 || mask->valueint > 127) return false;
            output.alarm_weekday_mask = static_cast<std::uint8_t>(mask->valueint);
        } else if (mask != nullptr && !cJSON_IsNull(mask)) {
            return false;
        }
        return copy_json_string(
                   command, "alarmTime", output.alarm_time,
                   sizeof(output.alarm_time)) &&
               copy_json_string(
                   command, "alarmRecurrence", output.alarm_recurrence,
                   sizeof(output.alarm_recurrence)) &&
               copy_json_string(
                   command, "alarmDate", output.alarm_date,
                   sizeof(output.alarm_date), false) &&
               copy_json_string(
                   command, "alarmLabel", output.alarm_label,
                   sizeof(output.alarm_label), false);
    }
    if (std::strcmp(type, "CANCEL_ALL_ALARMS") == 0) {
        output.type = VoiceDeviceCommandType::kCancelAllAlarms;
        return true;
    }
    if (std::strcmp(type, "REQUEST_DEEP_SLEEP") == 0) {
        output.type = VoiceDeviceCommandType::kRequestDeepSleep;
        return true;
    }
    return false;
}

void put_le16(std::uint8_t* output, std::size_t offset, std::uint16_t value)
{
    output[offset] = static_cast<std::uint8_t>(value);
    output[offset + 1U] = static_cast<std::uint8_t>(value >> 8U);
}

void put_le32(std::uint8_t* output, std::size_t offset, std::uint32_t value)
{
    output[offset] = static_cast<std::uint8_t>(value);
    output[offset + 1U] = static_cast<std::uint8_t>(value >> 8U);
    output[offset + 2U] = static_cast<std::uint8_t>(value >> 16U);
    output[offset + 3U] = static_cast<std::uint8_t>(value >> 24U);
}

void make_wav_header(std::uint8_t output[44], std::size_t pcm_bytes)
{
    std::memset(output, 0, 44U);
    std::memcpy(output + 0U, "RIFF", 4U);
    put_le32(output, 4U, 36U + static_cast<std::uint32_t>(pcm_bytes));
    std::memcpy(output + 8U, "WAVE", 4U);
    std::memcpy(output + 12U, "fmt ", 4U);
    put_le32(output, 16U, 16U);
    put_le16(output, 20U, 1U);
    put_le16(output, 22U, 1U);
    put_le32(output, 24U, 16000U);
    put_le32(output, 28U, 32000U);
    put_le16(output, 32U, 2U);
    put_le16(output, 34U, 16U);
    std::memcpy(output + 36U, "data", 4U);
    put_le32(output, 40U, static_cast<std::uint32_t>(pcm_bytes));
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

VoiceRequestError map_transport_error(DeviceHttpError error)
{
    switch (error) {
        case DeviceHttpError::kNone: return VoiceRequestError::kNone;
        case DeviceHttpError::kWifiUnavailable: return VoiceRequestError::kWifiUnavailable;
        case DeviceHttpError::kAuthUnavailable: return VoiceRequestError::kAuth;
        case DeviceHttpError::kNoMemory: return VoiceRequestError::kNoMemory;
        case DeviceHttpError::kDns: return VoiceRequestError::kDns;
        case DeviceHttpError::kTls: return VoiceRequestError::kTls;
        case DeviceHttpError::kConnectTimeout: return VoiceRequestError::kConnectTimeout;
        case DeviceHttpError::kHttpTimeout: return VoiceRequestError::kHttpTimeout;
        case DeviceHttpError::kCancelled: return VoiceRequestError::kCancelled;
        case DeviceHttpError::kInvalidArgument: return VoiceRequestError::kWav;
        case DeviceHttpError::kRead:
        case DeviceHttpError::kResponseTooLarge:
            return VoiceRequestError::kResponseRead;
        case DeviceHttpError::kConnection:
        case DeviceHttpError::kWrite:
            return VoiceRequestError::kTransport;
    }
    return VoiceRequestError::kTransport;
}

cJSON* parse_envelope(
    char* json,
    std::size_t length,
    const cJSON*& data,
    char* code,
    std::size_t code_size)
{
    cJSON* root = cJSON_ParseWithLength(json, length);
    if (root == nullptr) return nullptr;
    if (!copy_json_string(root, "code", code, code_size)) {
        cJSON_Delete(root);
        return nullptr;
    }
    data = json_item(root, "data");
    return root;
}

VoiceRequestError backend_error_category(const char* code, int status)
{
    if (status == 401 || std::strcmp(code, "DEVICE_NOT_BOUND") == 0 ||
        std::strcmp(code, "DEVICE_REVOKED") == 0) {
        return VoiceRequestError::kAuth;
    }
    if (std::strcmp(code, "VOICE_PROVIDER_NOT_CONFIGURED") == 0 ||
        std::strcmp(code, "VOICE_PROVIDER_UNAVAILABLE") == 0 ||
        std::strcmp(code, "VOICE_DISABLED") == 0) {
        return VoiceRequestError::kProviderUnavailable;
    }
    if (std::strcmp(code, "VOICE_FREE_QUOTA_EXHAUSTED") == 0) {
        return VoiceRequestError::kFreeQuotaExhausted;
    }
    if (std::strcmp(code, "VOICE_SESSION_NOT_FOUND") == 0 ||
        std::strcmp(code, "VOICE_SESSION_CANCELLED") == 0) {
        return VoiceRequestError::kSession;
    }
    if (std::strcmp(code, "VOICE_SEQUENCE_STALE") == 0) {
        return VoiceRequestError::kSequence;
    }
    if (std::strcmp(code, "VOICE_AUDIO_INVALID") == 0 ||
        std::strcmp(code, "VOICE_AUDIO_TOO_LONG") == 0) {
        return VoiceRequestError::kWav;
    }
    if (status >= 500) return VoiceRequestError::kHttp5xx;
    if (status >= 400) return VoiceRequestError::kHttp4xx;
    return VoiceRequestError::kResponseInvalid;
}

void log_request_error(
    VoiceRequestError error,
    const DeviceHttpResult& http,
    const char* backend_code,
    std::int64_t request_elapsed_ms = -1)
{
    if (request_elapsed_ms >= 0) {
        ESP_LOGE(
            kTag,
            "%s status=%d backend=%s transport=%s esp=%s tls=0x%x detail=%d flags=%d requestElapsedMs=%lld",
            VoiceRequestWorker::error_log_name(error),
            http.status,
            backend_code != nullptr && backend_code[0] != '\0' ? backend_code : "-",
            DeviceHttpTransport::error_name(http.error),
            esp_err_to_name(http.esp_error),
            static_cast<unsigned>(http.tls_error),
            http.tls_detail,
            http.tls_flags,
            static_cast<long long>(request_elapsed_ms));
        return;
    }
    ESP_LOGE(
        kTag,
        "%s status=%d backend=%s transport=%s esp=%s tls=0x%x detail=%d flags=%d",
        VoiceRequestWorker::error_log_name(error),
        http.status,
        backend_code != nullptr && backend_code[0] != '\0' ? backend_code : "-",
        DeviceHttpTransport::error_name(http.error),
        esp_err_to_name(http.esp_error),
        static_cast<unsigned>(http.tls_error),
        http.tls_detail,
        http.tls_flags);
}

}  // namespace

bool VoiceRequestWorker::start()
{
    if (task_ != nullptr || shared_worker_) return true;
    response_buffer_ = static_cast<char*>(heap_caps_malloc(
        kJsonResponseCapacity, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (response_buffer_ == nullptr) return false;
    request_queue_ = xQueueCreate(1U, sizeof(Request));
    result_queue_ = xQueueCreate(1U, sizeof(VoiceWorkerResult));
    cancel_queue_ = xQueueCreate(1U, sizeof(CancelRequest));
    if (request_queue_ == nullptr || result_queue_ == nullptr || cancel_queue_ == nullptr) {
        if (request_queue_ != nullptr) vQueueDelete(request_queue_);
        if (result_queue_ != nullptr) vQueueDelete(result_queue_);
        if (cancel_queue_ != nullptr) vQueueDelete(cancel_queue_);
        request_queue_ = nullptr;
        result_queue_ = nullptr;
        cancel_queue_ = nullptr;
        heap_caps_free(response_buffer_);
        response_buffer_ = nullptr;
        return false;
    }
#if SPARK_DEVICE_API
    if (!connectivity::terminal_connectivity().register_shared_network_work(
            shared_worker_entry, this)) {
        vQueueDelete(request_queue_);
        vQueueDelete(result_queue_);
        vQueueDelete(cancel_queue_);
        request_queue_ = nullptr;
        result_queue_ = nullptr;
        cancel_queue_ = nullptr;
        heap_caps_free(response_buffer_);
        response_buffer_ = nullptr;
        return false;
    }
    shared_worker_ = true;
    ESP_LOGI(
        kTag,
        "VOICE_WORKER_READY executor=shared_connectivity stackBytes=%lu jsonBytes=%u",
        static_cast<unsigned long>(kTaskStackBytes),
        static_cast<unsigned>(kJsonResponseCapacity));
#else
    if (xTaskCreate(
            task_entry,
            "spark_voice_http",
            kTaskStackBytes,
            this,
            4,
            &task_) != pdPASS) {
        vQueueDelete(request_queue_);
        vQueueDelete(result_queue_);
        vQueueDelete(cancel_queue_);
        request_queue_ = nullptr;
        result_queue_ = nullptr;
        cancel_queue_ = nullptr;
        heap_caps_free(response_buffer_);
            response_buffer_ = nullptr;
            return false;
    }
#endif
    return true;
}

bool VoiceRequestWorker::submit(
    app::VoicePcmBuffer* pcm,
    const app::VoiceRecordingSummary& summary,
    std::uint32_t generation)
{
    if ((task_ == nullptr && !shared_worker_) || request_queue_ == nullptr || pcm == nullptr ||
        pcm->storage == nullptr || pcm->samples == nullptr ||
        pcm->storage_bytes < 44U + pcm->bytes || pcm->bytes == 0U ||
        generation == 0U ||
        __atomic_load_n(&pending_pcm_, __ATOMIC_ACQUIRE) != 0U) {
        return false;
    }
    Request request{*pcm, summary, generation};
    __atomic_store_n(&pending_pcm_, 1U, __ATOMIC_RELEASE);
    if (xQueueSend(request_queue_, &request, 0) != pdPASS) {
        __atomic_store_n(&pending_pcm_, 0U, __ATOMIC_RELEASE);
        return false;
    }
    *pcm = {};
#if SPARK_DEVICE_API
    if (shared_worker_ &&
        !connectivity::terminal_connectivity().notify_shared_network_work()) {
        Request rollback{};
        if (xQueueReceive(request_queue_, &rollback, 0) == pdPASS) {
            *pcm = rollback.pcm;
        }
        __atomic_store_n(&pending_pcm_, 0U, __ATOMIC_RELEASE);
        return false;
    }
#endif
    return true;
}

void VoiceRequestWorker::cancel_generation(std::uint32_t generation)
{
    if (generation != 0U) {
        __atomic_store_n(&cancelled_generation_, generation, __ATOMIC_RELEASE);
        // Session is worker-owned. Defer invalidation to the worker so a RED
        // arriving just after an HTTP completion cannot race its Session data.
        __atomic_store_n(
            &session_invalidation_requested_, 1U, __ATOMIC_RELEASE);
    }
}

void VoiceRequestWorker::cancel_active_response(const char* response_id)
{
    if (cancel_queue_ == nullptr || response_id == nullptr ||
        std::strlen(response_id) != 36U) {
        return;
    }
    CancelRequest request{};
    std::snprintf(request.response_id, sizeof(request.response_id), "%s", response_id);
    xQueueOverwrite(cancel_queue_, &request);
#if SPARK_DEVICE_API
    if (shared_worker_) {
        connectivity::terminal_connectivity().notify_shared_network_work();
    }
#endif
}

bool VoiceRequestWorker::poll(VoiceWorkerResult* result)
{
    return result != nullptr && result_queue_ != nullptr &&
           xQueueReceive(result_queue_, result, 0) == pdPASS;
}

bool VoiceRequestWorker::has_pending_pcm() const
{
    return __atomic_load_n(&pending_pcm_, __ATOMIC_ACQUIRE) != 0U;
}

void VoiceRequestWorker::release_pcm(app::VoicePcmBuffer* pcm)
{
    if (pcm != nullptr && (pcm->storage != nullptr || pcm->samples != nullptr)) {
        heap_caps_free(pcm->storage != nullptr
            ? static_cast<void*>(pcm->storage)
            : static_cast<void*>(pcm->samples));
        *pcm = {};
    }
}

void VoiceRequestWorker::release_result(VoiceWorkerResult* result)
{
    if (result == nullptr) return;
    if (result->audio.samples != nullptr) {
        heap_caps_free(result->audio.samples);
        result->audio = {};
    }
    if (result->text != nullptr) {
        heap_caps_free(result->text);
        result->text = nullptr;
    }
    result->text_received_bytes = 0U;
    result->text_stored_bytes = 0U;
    result->text_codepoints = 0U;
    result->text_truncated = false;
}

void VoiceRequestWorker::task_entry(void* context)
{
    static_cast<VoiceRequestWorker*>(context)->task_loop();
}

void VoiceRequestWorker::shared_worker_entry(void* context)
{
    if (context != nullptr) {
        static_cast<VoiceRequestWorker*>(context)->process_queued_work(0);
    }
}

[[noreturn]] void VoiceRequestWorker::task_loop()
{
    while (true) {
        process_queued_work(pdMS_TO_TICKS(20));
    }
}

void VoiceRequestWorker::process_queued_work(TickType_t wait_ticks)
{
    CancelRequest cancel_request{};
    if (xQueueReceive(cancel_queue_, &cancel_request, 0) == pdPASS) {
        process_cancel(cancel_request);
    }
    Request request{};
    if (xQueueReceive(request_queue_, &request, wait_ticks) != pdPASS) return;
    VoiceWorkerResult result = process(request);
    release_pcm(&request.pcm);
    log_tls_heap_state(kTag, "voice_pcm_released_after_upload");
    ESP_LOGI(kTag, "VOICE_PCM_FREE generation=%lu", static_cast<unsigned long>(request.generation));
    __atomic_store_n(&pending_pcm_, 0U, __ATOMIC_RELEASE);
    VoiceWorkerResult previous{};
    if (xQueueReceive(result_queue_, &previous, 0) == pdPASS) {
        release_result(&previous);
    }
    xQueueOverwrite(result_queue_, &result);
}

void VoiceRequestWorker::process_cancel(const CancelRequest& request)
{
    if (!session_.valid) return;
    char path[128]{};
    char body[128]{};
    std::snprintf(
        path,
        sizeof(path),
        "/api/device/voice/sessions/%s/cancel",
        session_.session_id);
    std::snprintf(
        body,
        sizeof(body),
        "{\"responseId\":\"%s\",\"sequence\":%llu}",
        request.response_id,
        static_cast<unsigned long long>(session_.next_sequence));
    ESP_LOGI(kTag, "VOICE_BACKEND_CANCEL_START response=%s", request.response_id);
    const DeviceHttpResult http = transport_.json_request(
        DeviceHttpMethod::kPost,
        path,
        body,
        response_buffer_,
        kJsonResponseCapacity);
    if (http.error == DeviceHttpError::kNone && http.status == 200) {
        ESP_LOGI(kTag, "VOICE_BACKEND_CANCEL_OK");
    } else {
        ESP_LOGW(
            kTag,
            "VOICE_BACKEND_CANCEL_FAILED status=%d transport=%s",
            http.status,
            DeviceHttpTransport::error_name(http.error));
    }
    invalidate_session();
}

bool VoiceRequestWorker::generation_cancelled(std::uint32_t generation) const
{
    return __atomic_load_n(&cancelled_generation_, __ATOMIC_ACQUIRE) == generation;
}

void VoiceRequestWorker::invalidate_session()
{
    session_ = {};
}

bool VoiceRequestWorker::check_capabilities(
    const Request& request,
    VoiceWorkerResult& result)
{
    if (generation_cancelled(request.generation)) {
        result.error = VoiceRequestError::kCancelled;
        return false;
    }
    const DeviceHttpResult http = transport_.json_request(
        DeviceHttpMethod::kGet,
        "/api/device/voice/capabilities",
        nullptr,
        response_buffer_,
        kJsonResponseCapacity);
    result.http_status = http.status;
    if (http.error != DeviceHttpError::kNone) {
        result.error = map_transport_error(http.error);
        log_request_error(result.error, http, nullptr);
        return false;
    }

    const cJSON* data = nullptr;
    char code[64]{};
    cJSON* root = parse_envelope(
        response_buffer_, http.response_bytes, data, code, sizeof(code));
    if (root == nullptr) {
        result.error = VoiceRequestError::kResponseInvalid;
        log_request_error(result.error, http, code);
        return false;
    }
    const JsonOwner owner_scope(root);

    if (http.status != 200 || std::strcmp(code, "OK") != 0) {
        result.error = backend_error_category(code, http.status);
        log_request_error(result.error, http, code);
        return false;
    }
    if (!cJSON_IsObject(data)) {
        result.error = VoiceRequestError::kResponseInvalid;
        log_request_error(result.error, http, code);
        return false;
    }
    const cJSON* capability = json_item(data, "capability");
    const cJSON* audio = json_item(data, "audio");
    const cJSON* fixture = json_item(capability, "fixtureMode");
    const cJSON* max_audio_bytes = json_item(data, "maxAudioBytes");
    const bool fixture_flag_valid = cJSON_IsBool(fixture);
    const bool fixture_mode = cJSON_IsTrue(fixture);
    const bool mode_valid = fixture_mode
        ? json_string_equals(capability, "effectiveMode", kFixtureMode)
        : json_string_equals(capability, "effectiveMode", kVoiceMode);
    const bool valid = json_string_equals(data, "contractVersion", kContractVersion) &&
        fixture_flag_valid && mode_valid &&
        json_string_equals(audio, "contentType", "audio/wav") &&
        json_string_equals(audio, "encoding", "PCM_S16LE") &&
        cJSON_IsNumber(json_item(audio, "sampleRateHz")) &&
        json_item(audio, "sampleRateHz")->valueint == 16000 &&
        cJSON_IsNumber(json_item(audio, "bitsPerSample")) &&
        json_item(audio, "bitsPerSample")->valueint == 16 &&
        cJSON_IsNumber(json_item(audio, "channels")) &&
        json_item(audio, "channels")->valueint == 1 &&
        cJSON_IsNumber(max_audio_bytes) &&
        max_audio_bytes->valuedouble >= static_cast<double>(44U + request.pcm.bytes);
    const char* mode = cJSON_IsString(json_item(capability, "effectiveMode"))
        ? json_item(capability, "effectiveMode")->valuestring
        : "-";
    ESP_LOGI(
        kTag,
        "VOICE_CAPABILITY fixture=%s mode=%s",
        cJSON_IsTrue(fixture) ? "true" : "false",
        mode != nullptr ? mode : "-");
    if (!valid) {
        result.error = VoiceRequestError::kProviderUnavailable;
        ESP_LOGE(kTag, "VOICE_PROVIDER_UNAVAILABLE");
        return false;
    }
    return true;
}

bool VoiceRequestWorker::create_session(
    const Request& request,
    VoiceWorkerResult& result)
{
    if (generation_cancelled(request.generation)) {
        result.error = VoiceRequestError::kCancelled;
        return false;
    }
    ESP_LOGI(kTag, "VOICE_SESSION_CREATE");
    const DeviceHttpResult http = transport_.json_request(
        DeviceHttpMethod::kPost,
        "/api/device/voice/sessions",
        "{\"conversationId\":null}",
        response_buffer_,
        kJsonResponseCapacity);
    result.http_status = http.status;
    if (http.error != DeviceHttpError::kNone) {
        result.error = map_transport_error(http.error);
        log_request_error(result.error, http, nullptr);
        return false;
    }

    const cJSON* data = nullptr;
    char code[64]{};
    cJSON* root = parse_envelope(
        response_buffer_, http.response_bytes, data, code, sizeof(code));
    if (root == nullptr) {
        result.error = VoiceRequestError::kResponseInvalid;
        log_request_error(result.error, http, code);
        return false;
    }
    const JsonOwner owner_scope(root);
    if (http.status != 200 || std::strcmp(code, "OK") != 0) {
        result.error = backend_error_category(code, http.status);
        log_request_error(result.error, http, code);
        return false;
    }
    if (!cJSON_IsObject(data)) {
        result.error = VoiceRequestError::kResponseInvalid;
        log_request_error(result.error, http, code);
        return false;
    }
    Session session{};
    const bool valid = copy_json_string(
            data, "sessionId", session.session_id, sizeof(session.session_id)) &&
        copy_json_string(
            data, "conversationId", session.conversation_id, sizeof(session.conversation_id)) &&
        copy_json_string(data, "expiresAt", session.expires_at, sizeof(session.expires_at)) &&
        copy_json_string(
            data, "effectiveMode", session.effective_mode, sizeof(session.effective_mode)) &&
        json_string_equals(data, "state", "CREATED") &&
        (std::strcmp(session.effective_mode, kFixtureMode) == 0 ||
         std::strcmp(session.effective_mode, kVoiceMode) == 0) &&
        std::strlen(session.session_id) == 36U &&
        std::strlen(session.conversation_id) == 36U;
    if (!valid) {
        result.error = VoiceRequestError::kSession;
        ESP_LOGE(kTag, "VOICE_SESSION_ERROR invalid create response");
        return false;
    }
    session.valid = true;
    session.next_sequence = 0U;
    session.created_us = esp_timer_get_time();
    session_ = session;
    ESP_LOGI(kTag, "VOICE_SESSION_READY session=%s", session_.session_id);
    return true;
}

bool VoiceRequestWorker::ensure_session(
    const Request& request,
    VoiceWorkerResult& result)
{
    const std::int64_t now = esp_timer_get_time();
    if (session_.valid && now - session_.created_us < kSessionSafetyTtlUs) {
        return true;
    }
    invalidate_session();
    return check_capabilities(request, result) && create_session(request, result);
}

VoiceWorkerResult VoiceRequestWorker::process(const Request& request)
{
    VoiceWorkerResult result{};
    result.generation = request.generation;
    if (__atomic_exchange_n(
            &session_invalidation_requested_, 0U, __ATOMIC_ACQ_REL) != 0U) {
        invalidate_session();
    }
    if (request.pcm.storage == nullptr || request.pcm.samples == nullptr ||
        request.pcm.storage_bytes < 44U + request.pcm.bytes ||
        reinterpret_cast<const std::uint8_t*>(request.pcm.samples) !=
            request.pcm.storage + 44U ||
        request.pcm.bytes == 0U ||
        request.pcm.bytes > DeviceHttpTransport::kMaximumPcmBytes ||
        request.pcm.bytes != request.summary.bytes ||
        (request.pcm.bytes % sizeof(std::int16_t)) != 0U) {
        result.error = VoiceRequestError::kWav;
        ESP_LOGE(kTag, "VOICE_WAV_ERROR invalid PCM ownership");
        return result;
    }
    if (generation_cancelled(request.generation)) {
        result.error = VoiceRequestError::kCancelled;
        invalidate_session();
        return result;
    }
    if (!ensure_session(request, result)) {
        if (result.error == VoiceRequestError::kCancelled) invalidate_session();
        return result;
    }
    if (generation_cancelled(request.generation)) {
        result.error = VoiceRequestError::kCancelled;
        invalidate_session();
        return result;
    }

    result.sequence = session_.next_sequence;
    std::snprintf(result.session_id, sizeof(result.session_id), "%s", session_.session_id);
    std::snprintf(
        result.conversation_id,
        sizeof(result.conversation_id),
        "%s",
        session_.conversation_id);
    make_uuid_v4(result.utterance_id);
    char path[128]{};
    if (std::snprintf(
            path,
            sizeof(path),
            "/api/device/voice/sessions/%s/audio",
            session_.session_id) >= static_cast<int>(sizeof(path))) {
        result.error = VoiceRequestError::kSession;
        invalidate_session();
        return result;
    }
    make_wav_header(request.pcm.storage, request.pcm.bytes);
    ESP_LOGI(
        kTag,
        "VOICE_HTTP_TIMEOUT_CONFIG ms=%d",
        DeviceHttpTransport::kVoiceResponseTimeoutMs);
    ESP_LOGI(
        kTag,
        "VOICE_HTTP_START sequence=%llu utterance=%s",
        static_cast<unsigned long long>(result.sequence),
        result.utterance_id);
    ESP_LOGI(
        kTag,
        "VOICE_WAV_STREAM pcm_bytes=%u content_length=%u",
        static_cast<unsigned>(request.pcm.bytes),
        static_cast<unsigned>(44U + request.pcm.bytes));

    const std::int64_t request_started_us = esp_timer_get_time();
    const DeviceHttpResult http = transport_.stream_wav(
        path,
        result.utterance_id,
        result.sequence,
        request.pcm.storage,
        44U + request.pcm.bytes,
        response_buffer_,
        kJsonResponseCapacity,
        &cancelled_generation_,
        request.generation);
    const std::int64_t request_elapsed_ms =
        (esp_timer_get_time() - request_started_us) / 1000LL;
    result.http_status = http.status;
    if (generation_cancelled(request.generation)) {
        result.error = VoiceRequestError::kCancelled;
        invalidate_session();
        return result;
    }
    if (http.error != DeviceHttpError::kNone) {
        result.error = map_transport_error(http.error);
        log_request_error(result.error, http, nullptr, request_elapsed_ms);
        invalidate_session();
        return result;
    }
    ESP_LOGI(
        kTag,
        "VOICE_HTTP_STATUS status=%d requestElapsedMs=%lld",
        http.status,
        static_cast<long long>(request_elapsed_ms));

    char code[64]{};
    cJSON* root = cJSON_ParseWithLength(response_buffer_, http.response_bytes);
    if (root == nullptr) {
        result.error = VoiceRequestError::kResponseJson;
        ESP_LOGE(
            kTag,
            "VOICE_RESPONSE_JSON_INVALID status=%d bytes=%u",
            http.status,
            static_cast<unsigned>(http.response_bytes));
        invalidate_session();
        return result;
    }
    const JsonOwner owner_scope(root);
    const bool has_code = copy_json_string(root, "code", code, sizeof(code));
    const cJSON* data = json_item(root, "data");
    if (http.status != 200) {
        result.error = backend_error_category(code, http.status);
        log_request_error(result.error, http, code);
        invalidate_session();
        return result;
    }
    if (!cJSON_IsObject(root) || !has_code || std::strcmp(code, "OK") != 0 ||
        !cJSON_IsObject(data)) {
        result.error = VoiceRequestError::kResponseEnvelope;
        ESP_LOGE(
            kTag,
            "VOICE_RESPONSE_ENVELOPE_INVALID status=%d code=%s data=%s",
            http.status,
            has_code ? code : "-",
            cJSON_IsObject(data) ? "object" : "invalid");
        invalidate_session();
        return result;
    }

    char response_session[37]{};
    char response_conversation[37]{};
    char response_utterance[37]{};
    char response_mode[24]{};
    const cJSON* sequence = json_item(data, "sequence");
    const cJSON* audio_content_type = json_item(data, "audioContentType");
    const bool required_fields = copy_json_string(
            data, "sessionId", response_session, sizeof(response_session)) &&
        copy_json_string(
            data, "conversationId", response_conversation, sizeof(response_conversation)) &&
        copy_json_string(
            data, "utteranceId", response_utterance, sizeof(response_utterance)) &&
        copy_json_string(
            data, "responseId", result.response_id, sizeof(result.response_id)) &&
        copy_json_string(
            data, "transcript", result.transcript, sizeof(result.transcript)) &&
        allocate_response_text(data, result) &&
        parse_device_command(data, result.device_command) &&
        copy_json_string(
            data, "effectiveMode", response_mode, sizeof(response_mode)) &&
        cJSON_IsNumber(sequence) &&
        json_string_equals(data, "state", "COMPLETED") &&
        std::strcmp(response_mode, session_.effective_mode) == 0 &&
        std::strlen(response_session) == 36U &&
        std::strlen(response_conversation) == 36U &&
        std::strlen(response_utterance) == 36U &&
        std::strlen(result.response_id) == 36U &&
        (std::strcmp(response_mode, kVoiceMode) == 0
             ? (cJSON_IsString(audio_content_type) &&
                std::strcmp(audio_content_type->valuestring, kResponseAudioContentType) == 0)
             : text_only_audio_content_type_valid(
                   audio_content_type != nullptr, cJSON_IsNull(audio_content_type)));
    if (!required_fields) {
        result.error = VoiceRequestError::kResponseFields;
        ESP_LOGE(kTag, "VOICE_RESPONSE_FIELDS_INVALID");
        invalidate_session();
        return result;
    }
    if (std::strcmp(response_session, result.session_id) != 0 ||
        std::strcmp(response_conversation, result.conversation_id) != 0) {
        result.error = VoiceRequestError::kResponseSessionMismatch;
        ESP_LOGE(kTag, "VOICE_RESPONSE_SESSION_MISMATCH");
        invalidate_session();
        return result;
    }
    if (std::strcmp(response_utterance, result.utterance_id) != 0) {
        result.error = VoiceRequestError::kResponseUtteranceMismatch;
        ESP_LOGE(kTag, "VOICE_RESPONSE_UTTERANCE_MISMATCH");
        invalidate_session();
        return result;
    }
    if (sequence->valuedouble != static_cast<double>(result.sequence)) {
        result.error = VoiceRequestError::kResponseSequenceMismatch;
        ESP_LOGE(kTag, "VOICE_RESPONSE_SEQUENCE_MISMATCH");
        invalidate_session();
        return result;
    }
    if (std::strcmp(response_mode, kVoiceMode) == 0) {
        std::snprintf(
            result.audio_content_type,
            sizeof(result.audio_content_type),
            "%s",
            kResponseAudioContentType);
        auto* audio = static_cast<std::uint8_t*>(heap_caps_malloc(
            DeviceHttpTransport::kMaximumResponseAudioBytes + 1U,
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (audio == nullptr) {
            result.error = VoiceRequestError::kNoMemory;
            ESP_LOGE(kTag, "VOICE_RESPONSE_AUDIO_NO_MEMORY");
            invalidate_session();
            return result;
        }
        char audio_path[128]{};
        std::snprintf(
            audio_path,
            sizeof(audio_path),
            "/api/device/voice/responses/%s/audio",
            result.response_id);
        ESP_LOGI(kTag, "VOICE_RESPONSE_AUDIO_DOWNLOAD_START response=%s", result.response_id);
        const DeviceHttpResult audio_http = transport_.binary_get(
            audio_path,
            audio,
            DeviceHttpTransport::kMaximumResponseAudioBytes + 1U,
            &cancelled_generation_,
            request.generation);
        if (generation_cancelled(request.generation)) {
            heap_caps_free(audio);
            result.error = VoiceRequestError::kCancelled;
            invalidate_session();
            return result;
        }
        if (audio_http.error != DeviceHttpError::kNone || audio_http.status != 200 ||
            audio_http.response_bytes == 0U ||
            audio_http.response_bytes > DeviceHttpTransport::kMaximumResponseAudioBytes ||
            (audio_http.response_bytes % sizeof(std::int16_t)) != 0U) {
            heap_caps_free(audio);
            result.error = VoiceRequestError::kResponseAudio;
            log_request_error(result.error, audio_http, nullptr);
            invalidate_session();
            return result;
        }
        result.audio.samples = reinterpret_cast<std::int16_t*>(audio);
        result.audio.bytes = audio_http.response_bytes;
        result.audio.sample_rate = kResponseAudioSampleRate;
        ESP_LOGI(
            kTag,
            "VOICE_RESPONSE_AUDIO_READY bytes=%u sampleRate=%lu",
            static_cast<unsigned>(result.audio.bytes),
            static_cast<unsigned long>(result.audio.sample_rate));
    } else {
        result.audio_content_type[0] = '\0';
    }
    std::snprintf(result.effective_mode, sizeof(result.effective_mode), "%s", response_mode);
    result.success = true;
    result.error = VoiceRequestError::kNone;
    ++session_.next_sequence;
    ESP_LOGI(
        kTag,
        "VOICE_RESPONSE_OK sequence=%llu mode=%s textBytes=%u textCodepoints=%u truncated=%s command=%u",
        static_cast<unsigned long long>(result.sequence),
        result.effective_mode,
        static_cast<unsigned>(result.text_stored_bytes),
        static_cast<unsigned>(result.text_codepoints),
        result.text_truncated ? "true" : "false",
        static_cast<unsigned>(result.device_command.type));
    return result;
}

const char* VoiceRequestWorker::error_log_name(VoiceRequestError error)
{
    switch (error) {
        case VoiceRequestError::kNone: return "VOICE_OK";
        case VoiceRequestError::kWifiUnavailable: return "VOICE_WIFI_UNAVAILABLE";
        case VoiceRequestError::kDns: return "VOICE_DNS_ERROR";
        case VoiceRequestError::kTls: return "VOICE_TLS_ERROR";
        case VoiceRequestError::kConnectTimeout: return "VOICE_CONNECT_TIMEOUT";
        case VoiceRequestError::kHttpTimeout: return "VOICE_HTTP_TIMEOUT";
        case VoiceRequestError::kHttp4xx: return "VOICE_HTTP_4XX";
        case VoiceRequestError::kHttp5xx: return "VOICE_HTTP_5XX";
        case VoiceRequestError::kAuth: return "VOICE_AUTH_ERROR";
        case VoiceRequestError::kProviderUnavailable: return "VOICE_PROVIDER_UNAVAILABLE";
        case VoiceRequestError::kFreeQuotaExhausted: return "VOICE_FREE_QUOTA_EXHAUSTED";
        case VoiceRequestError::kSession: return "VOICE_SESSION_ERROR";
        case VoiceRequestError::kSequence: return "VOICE_SEQUENCE_ERROR";
        case VoiceRequestError::kWav: return "VOICE_WAV_ERROR";
        case VoiceRequestError::kResponseInvalid: return "VOICE_RESPONSE_INVALID";
        case VoiceRequestError::kResponseRead: return "VOICE_RESPONSE_READ_FAILED";
        case VoiceRequestError::kResponseJson: return "VOICE_RESPONSE_JSON_INVALID";
        case VoiceRequestError::kResponseEnvelope: return "VOICE_RESPONSE_ENVELOPE_INVALID";
        case VoiceRequestError::kResponseSessionMismatch:
            return "VOICE_RESPONSE_SESSION_MISMATCH";
        case VoiceRequestError::kResponseUtteranceMismatch:
            return "VOICE_RESPONSE_UTTERANCE_MISMATCH";
        case VoiceRequestError::kResponseSequenceMismatch:
            return "VOICE_RESPONSE_SEQUENCE_MISMATCH";
        case VoiceRequestError::kResponseFields: return "VOICE_RESPONSE_FIELDS_INVALID";
        case VoiceRequestError::kResponseAudio: return "VOICE_RESPONSE_AUDIO_FAILED";
        case VoiceRequestError::kNoMemory: return "VOICE_NO_MEMORY";
        case VoiceRequestError::kTransport: return "VOICE_CONNECTION_ERROR";
        case VoiceRequestError::kCancelled: return "VOICE_REQUEST_CANCELLED";
    }
    return "VOICE_UNKNOWN_ERROR";
}

const char* VoiceRequestWorker::error_ui_detail(VoiceRequestError error)
{
    switch (error) {
        case VoiceRequestError::kProviderUnavailable: return "PROVIDER";
        case VoiceRequestError::kFreeQuotaExhausted: return "免费额度已用完";
        case VoiceRequestError::kSession:
        case VoiceRequestError::kSequence:
            return "SESSION";
        case VoiceRequestError::kHttp4xx:
        case VoiceRequestError::kHttp5xx:
        case VoiceRequestError::kResponseInvalid:
        case VoiceRequestError::kWav:
            return "SERVER";
        case VoiceRequestError::kResponseRead: return "READ";
        case VoiceRequestError::kResponseJson: return "JSON";
        case VoiceRequestError::kResponseEnvelope: return "CONTRACT";
        case VoiceRequestError::kResponseSessionMismatch: return "SESSION ID";
        case VoiceRequestError::kResponseUtteranceMismatch: return "UTTERANCE";
        case VoiceRequestError::kResponseSequenceMismatch: return "SEQUENCE";
        case VoiceRequestError::kResponseFields: return "FIELDS";
        case VoiceRequestError::kResponseAudio: return "AUDIO";
        case VoiceRequestError::kAuth: return "AUTH";
        case VoiceRequestError::kNone:
        case VoiceRequestError::kCancelled:
            return "";
        default:
            return "NETWORK";
    }
}

}  // namespace spark::network
