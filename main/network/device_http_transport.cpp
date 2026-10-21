#include "network/device_http_transport.h"
#include "network/http_request_gate.h"
#include "network/tls_heap_diagnostics.h"
#include "network/wav_upload_progress.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>

#include "connectivity/terminal_connectivity.h"

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_tls_errors.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

namespace spark::network {
namespace {

constexpr char kNvsNamespace[] = "spark_term";
constexpr char kDeviceTokenKey[] = "device_token";
// Keep connection, TLS, upload and small-response operations at the existing
// bound. Only the Qwen-backed voice response wait needs the longer deadline.
constexpr int kNetworkOperationTimeoutMs = 12000;
constexpr int kVoiceAsyncPollTimeoutMs = 250;
constexpr std::int64_t kVoiceRequestDeadlineMs =
    kNetworkOperationTimeoutMs + DeviceHttpTransport::kVoiceResponseTimeoutMs;

class ScopedHttpClientLogLevel {
public:
    ScopedHttpClientLogLevel()
        : previous_(esp_log_level_get("HTTP_CLIENT"))
    {
        // fetch_headers reports every intentional poll timeout as a warning.
        // Keep real HTTP_CLIENT errors visible without flooding the serial log.
        esp_log_level_set("HTTP_CLIENT", ESP_LOG_ERROR);
    }

    ~ScopedHttpClientLogLevel()
    {
        esp_log_level_set("HTTP_CLIENT", previous_);
    }

    ScopedHttpClientLogLevel(const ScopedHttpClientLogLevel&) = delete;
    ScopedHttpClientLogLevel& operator=(const ScopedHttpClientLogLevel&) = delete;

private:
    esp_log_level_t previous_;
};

struct RequestSecrets {
    char token[193]{};
    char authorization[208]{};
    char url[320]{};

    ~RequestSecrets()
    {
        std::memset(token, 0, sizeof(token));
        std::memset(authorization, 0, sizeof(authorization));
    }
};

struct HttpCapture {
    char* data = nullptr;
    std::size_t capacity = 0U;
    std::size_t length = 0U;
    bool overflow = false;
    const std::uint32_t* cancelled_generation = nullptr;
    std::uint32_t generation = 0U;
    bool cancelled = false;
    bool response_started = false;
    bool finished = false;
    bool log_heap = false;
    bool connected_heap_logged = false;
};

bool cancelled(const std::uint32_t* cancelled_generation, std::uint32_t generation)
{
    return cancelled_generation != nullptr &&
           __atomic_load_n(cancelled_generation, __ATOMIC_ACQUIRE) == generation;
}

esp_err_t capture_event(esp_http_client_event_t* event)
{
    auto* capture = static_cast<HttpCapture*>(event->user_data);
    if (capture != nullptr &&
        cancelled(capture->cancelled_generation, capture->generation)) {
        capture->cancelled = true;
        return ESP_FAIL;
    }
    if (capture != nullptr && event->event_id == HTTP_EVENT_ON_HEADER) {
        capture->response_started = true;
    }
    if (capture != nullptr && event->event_id == HTTP_EVENT_ON_FINISH) {
        capture->finished = true;
    }
    if (capture != nullptr && capture->log_heap &&
        event->event_id == HTTP_EVENT_ON_CONNECTED &&
        !capture->connected_heap_logged) {
        capture->connected_heap_logged = true;
        log_tls_heap_state("spark_http_transport", "voice_tls_connected");
    }
    if (capture == nullptr || event->event_id != HTTP_EVENT_ON_DATA ||
        event->data_len <= 0) {
        return ESP_OK;
    }
    const std::size_t bytes = static_cast<std::size_t>(event->data_len);
    if (capture->length + bytes + 1U > capture->capacity) {
        capture->overflow = true;
        return ESP_OK;
    }
    std::memcpy(capture->data + capture->length, event->data, bytes);
    capture->length += bytes;
    capture->data[capture->length] = '\0';
    return ESP_OK;
}

bool load_request_secrets(const char* path, RequestSecrets& secrets)
{
    if (path == nullptr || path[0] != '/') return false;
    nvs_handle_t handle = 0;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &handle) != ESP_OK) return false;
    std::size_t token_size = sizeof(secrets.token);
    const esp_err_t token_error =
        nvs_get_str(handle, kDeviceTokenKey, secrets.token, &token_size);
    nvs_close(handle);
    if (token_error != ESP_OK || secrets.token[0] == '\0') return false;
    if (std::snprintf(
            secrets.authorization,
            sizeof(secrets.authorization),
            "Device %s",
            secrets.token) >= static_cast<int>(sizeof(secrets.authorization))) {
        return false;
    }
    return std::snprintf(
               secrets.url,
               sizeof(secrets.url),
               "%s%s",
               DeviceHttpTransport::kBaseUrl,
               path) < static_cast<int>(sizeof(secrets.url));
}

void capture_tls_error(esp_http_client_handle_t client, DeviceHttpResult& result)
{
    result.tls_error = esp_http_client_get_and_clear_last_tls_error(
        client, &result.tls_detail, &result.tls_flags);
}

DeviceHttpError classify_transport_error(esp_err_t error, esp_err_t tls_error)
{
    if (tls_error == ESP_ERR_ESP_TLS_CANNOT_RESOLVE_HOSTNAME) {
        return DeviceHttpError::kDns;
    }
    if (tls_error == ESP_ERR_ESP_TLS_CONNECTION_TIMEOUT) {
        return DeviceHttpError::kConnectTimeout;
    }
    if (tls_error != ESP_OK) return DeviceHttpError::kTls;
    if (error == ESP_ERR_HTTP_CONNECTING) return DeviceHttpError::kConnectTimeout;
    if (error == ESP_ERR_HTTP_READ_TIMEOUT || error == ESP_ERR_HTTP_EAGAIN ||
        error == ESP_ERR_TIMEOUT) {
        return DeviceHttpError::kHttpTimeout;
    }
    if (error == ESP_ERR_HTTP_WRITE_DATA) return DeviceHttpError::kWrite;
    if (error == ESP_ERR_HTTP_FETCH_HEADER ||
        error == ESP_ERR_HTTP_INCOMPLETE_DATA) {
        return DeviceHttpError::kRead;
    }
    return DeviceHttpError::kConnection;
}

esp_http_client_handle_t initialize_client(
    const char* path,
    RequestSecrets& secrets,
    DeviceHttpResult& result,
    http_event_handle_cb event_handler,
    void* user_data,
    bool async = false,
    int timeout_ms = kNetworkOperationTimeoutMs)
{
    if (!connectivity::terminal_connectivity().wifi_connected()) {
        result.error = DeviceHttpError::kWifiUnavailable;
        return nullptr;
    }
    if (!load_request_secrets(path, secrets)) {
        result.error = DeviceHttpError::kAuthUnavailable;
        return nullptr;
    }

    esp_http_client_config_t configuration{};
    configuration.url = secrets.url;
    configuration.event_handler = event_handler;
    configuration.user_data = user_data;
    configuration.crt_bundle_attach = esp_crt_bundle_attach;
    configuration.timeout_ms = timeout_ms;
    configuration.buffer_size = 1024;
    configuration.buffer_size_tx = 1024;
    configuration.is_async = async;
    esp_http_client_handle_t client = esp_http_client_init(&configuration);
    if (client == nullptr) {
        result.error = DeviceHttpError::kNoMemory;
        result.esp_error = ESP_ERR_NO_MEM;
        return nullptr;
    }
    esp_err_t header_error =
        esp_http_client_set_header(client, "Authorization", secrets.authorization);
    if (header_error == ESP_OK) {
        header_error = esp_http_client_set_header(
            client,
            "X-Spark-Firmware-Version",
            DeviceHttpTransport::kFirmwareVersion);
    }
    if (header_error == ESP_OK) {
        header_error =
            esp_http_client_set_header(client, "Accept", "application/json");
    }
    if (header_error != ESP_OK) {
        result.esp_error = header_error;
        result.error = DeviceHttpError::kNoMemory;
        esp_http_client_cleanup(client);
        return nullptr;
    }
    return client;
}

}  // namespace

DeviceHttpResult DeviceHttpTransport::json_request(
    DeviceHttpMethod method,
    const char* path,
    const char* json_body,
    char* response,
    std::size_t response_capacity) const
{
    DeviceHttpResult result{};
    if (path == nullptr || response == nullptr || response_capacity < 2U) {
        result.error = DeviceHttpError::kInvalidArgument;
        result.esp_error = ESP_ERR_INVALID_ARG;
        return result;
    }
    HttpRequestGuard request_guard;
    if (!request_guard) {
        result.error = DeviceHttpError::kNoMemory;
        result.esp_error = ESP_ERR_NO_MEM;
        return result;
    }
    response[0] = '\0';
    RequestSecrets secrets;
    HttpCapture capture{response, response_capacity, 0U, false, nullptr, 0U, false};
    esp_http_client_handle_t client = initialize_client(
        path, secrets, result, capture_event, &capture);
    if (client == nullptr) return result;

    esp_err_t configure_error = esp_http_client_set_method(
        client, method == DeviceHttpMethod::kGet ? HTTP_METHOD_GET : HTTP_METHOD_POST);
    if (configure_error == ESP_OK && json_body != nullptr) {
        configure_error =
            esp_http_client_set_header(client, "Content-Type", "application/json");
    }
    if (configure_error == ESP_OK && json_body != nullptr) {
        configure_error = esp_http_client_set_post_field(
            client, json_body, static_cast<int>(std::strlen(json_body)));
    }
    if (configure_error != ESP_OK) {
        result.esp_error = configure_error;
        result.error = DeviceHttpError::kNoMemory;
        esp_http_client_cleanup(client);
        return result;
    }
    result.esp_error = esp_http_client_perform(client);
    result.status = result.esp_error == ESP_OK
        ? esp_http_client_get_status_code(client)
        : 0;
    result.response_bytes = capture.length;
    if (result.esp_error != ESP_OK) {
        capture_tls_error(client, result);
        result.error = classify_transport_error(result.esp_error, result.tls_error);
    } else if (capture.overflow) {
        result.error = DeviceHttpError::kResponseTooLarge;
    }
    esp_http_client_cleanup(client);
    return result;
}

DeviceHttpResult DeviceHttpTransport::binary_get(
    const char* path,
    std::uint8_t* response,
    std::size_t response_capacity,
    const std::uint32_t* cancelled_generation,
    std::uint32_t generation) const
{
    DeviceHttpResult result{};
    if (path == nullptr || response == nullptr || response_capacity < 2U ||
        response_capacity > kMaximumResponseAudioBytes + 1U) {
        result.error = DeviceHttpError::kInvalidArgument;
        result.esp_error = ESP_ERR_INVALID_ARG;
        return result;
    }
    HttpRequestGuard request_guard;
    if (!request_guard) {
        result.error = DeviceHttpError::kNoMemory;
        result.esp_error = ESP_ERR_NO_MEM;
        return result;
    }
    RequestSecrets secrets;
    HttpCapture capture{
        reinterpret_cast<char*>(response),
        response_capacity,
        0U,
        false,
        cancelled_generation,
        generation,
        false,
    };
    esp_http_client_handle_t client = initialize_client(
        path, secrets, result, capture_event, &capture);
    if (client == nullptr) return result;
    esp_err_t configure_error = esp_http_client_set_method(client, HTTP_METHOD_GET);
    if (configure_error == ESP_OK) {
        configure_error = esp_http_client_set_header(client, "Accept", "audio/pcm");
    }
    if (configure_error != ESP_OK) {
        result.esp_error = configure_error;
        result.error = DeviceHttpError::kNoMemory;
        esp_http_client_cleanup(client);
        return result;
    }
    result.esp_error = esp_http_client_perform(client);
    result.status = result.esp_error == ESP_OK
        ? esp_http_client_get_status_code(client)
        : 0;
    result.response_bytes = capture.length;
    if (capture.cancelled || cancelled(cancelled_generation, generation)) {
        result.error = DeviceHttpError::kCancelled;
    } else if (result.esp_error != ESP_OK) {
        capture_tls_error(client, result);
        result.error = classify_transport_error(result.esp_error, result.tls_error);
    } else if (capture.overflow) {
        result.error = DeviceHttpError::kResponseTooLarge;
    }
    esp_http_client_cleanup(client);
    return result;
}

DeviceHttpResult DeviceHttpTransport::stream_wav(
    const char* path,
    const char* utterance_id,
    std::uint64_t sequence,
    const std::uint8_t* wav,
    std::size_t wav_bytes,
    char* response,
    std::size_t response_capacity,
    const std::uint32_t* cancelled_generation,
    std::uint32_t generation) const
{
    DeviceHttpResult result{};
    if (path == nullptr || utterance_id == nullptr || wav == nullptr ||
        wav_bytes <= 44U || wav_bytes > 44U + kMaximumPcmBytes ||
        ((wav_bytes - 44U) % sizeof(std::int16_t)) != 0U || response == nullptr ||
        response_capacity < 2U) {
        result.error = DeviceHttpError::kInvalidArgument;
        result.esp_error = ESP_ERR_INVALID_ARG;
        return result;
    }
    HttpRequestGuard request_guard;
    if (!request_guard) {
        result.error = DeviceHttpError::kNoMemory;
        result.esp_error = ESP_ERR_NO_MEM;
        return result;
    }
    response[0] = '\0';
    const std::size_t total_bytes = wav_bytes;
    const int content_length = static_cast<int>(total_bytes);
    log_tls_heap_state("spark_http_transport", "voice_before_http_client_init");

    RequestSecrets secrets;
    HttpCapture capture{
        response,
        response_capacity,
        0U,
        false,
        cancelled_generation,
        generation,
        false,
        false,
        false,
        true,
        false,
    };
    esp_http_client_handle_t client = initialize_client(
        path,
        secrets,
        result,
        capture_event,
        &capture,
        true,
        kVoiceAsyncPollTimeoutMs);
    if (client == nullptr) return result;
    log_tls_heap_state("spark_http_transport", "voice_after_http_client_init");

    char sequence_text[24]{};
    std::snprintf(
        sequence_text,
        sizeof(sequence_text),
        "%llu",
        static_cast<unsigned long long>(sequence));
    esp_err_t configure_error =
        esp_http_client_set_method(client, HTTP_METHOD_POST);
    if (configure_error == ESP_OK) {
        configure_error =
            esp_http_client_set_header(client, "Content-Type", "audio/wav");
    }
    if (configure_error == ESP_OK) {
        configure_error = esp_http_client_set_header(
            client, "X-Spark-Utterance-Id", utterance_id);
    }
    if (configure_error == ESP_OK) {
        configure_error =
            esp_http_client_set_header(client, "X-Spark-Sequence", sequence_text);
    }
    if (configure_error == ESP_OK) {
        configure_error = esp_http_client_set_post_field(
            client,
            reinterpret_cast<const char*>(wav),
            content_length);
    }
    if (configure_error != ESP_OK) {
        result.esp_error = configure_error;
        result.error = DeviceHttpError::kNoMemory;
        log_tls_heap_state("spark_http_transport", "voice_configure_failed");
        esp_http_client_cleanup(client);
        return result;
    }
    log_tls_heap_state("spark_http_transport", "voice_upload_start");

    const std::int64_t upload_started_us = esp_timer_get_time();
    const std::uint64_t upload_started_ms =
        static_cast<std::uint64_t>(upload_started_us / 1000LL);
    const AsyncUploadDeadline deadline(
        upload_started_ms,
        static_cast<std::uint64_t>(kVoiceRequestDeadlineMs));
    ESP_LOGI(
        "spark_http_transport",
        "VOICE_UPLOAD_ASYNC_START total=%u contentLength=%d pollMs=%d "
        "absoluteDeadlineMs=%lld psramBuffer=true",
        static_cast<unsigned>(total_bytes),
        content_length,
        kVoiceAsyncPollTimeoutMs,
        static_cast<long long>(kVoiceRequestDeadlineMs));

    unsigned attempts = 0U;
    unsigned retries = 0U;
    bool complete = false;
    const ScopedHttpClientLogLevel log_level_scope;
    while (true) {
        const std::uint64_t now_ms =
            static_cast<std::uint64_t>(esp_timer_get_time() / 1000LL);
        if (cancelled(cancelled_generation, generation) || capture.cancelled) {
            result.error = DeviceHttpError::kCancelled;
            result.esp_error = ESP_OK;
            ESP_LOGI(
                "spark_http_transport",
                "VOICE_UPLOAD_CANCELLED attempts=%u retries=%u elapsedMs=%lld",
                attempts,
                retries,
                static_cast<long long>((esp_timer_get_time() - upload_started_us) / 1000LL));
            break;
        }
        if (deadline.expired(now_ms)) {
            result.error = DeviceHttpError::kHttpTimeout;
            result.esp_error = ESP_ERR_TIMEOUT;
            ESP_LOGE(
                "spark_http_transport",
                "VOICE_UPLOAD_DEADLINE attempts=%u retries=%u elapsedMs=%lld deadlineMs=%lld",
                attempts,
                retries,
                static_cast<long long>((esp_timer_get_time() - upload_started_us) / 1000LL),
                static_cast<long long>(kVoiceRequestDeadlineMs));
            break;
        }

        const std::int64_t attempt_started_us = esp_timer_get_time();
        errno = 0;
        const esp_err_t perform_error = esp_http_client_perform(client);
        const int saved_errno = errno;
        ++attempts;
        if (cancelled(cancelled_generation, generation) || capture.cancelled) {
            result.error = DeviceHttpError::kCancelled;
            result.esp_error = ESP_OK;
            break;
        }
        const AsyncHttpDisposition disposition = classify_async_http_result(
            perform_error, ESP_OK, ESP_ERR_HTTP_EAGAIN);
        ESP_LOGI(
            "spark_http_transport",
            "VOICE_UPLOAD_ASYNC_STEP attempt=%u retries=%u result=%s errno=%d "
            "durationMs=%lld elapsedMs=%lld responseStarted=%s action=%s",
            attempts,
            retries,
            esp_err_to_name(perform_error),
            saved_errno,
            static_cast<long long>((esp_timer_get_time() - attempt_started_us) / 1000LL),
            static_cast<long long>((esp_timer_get_time() - upload_started_us) / 1000LL),
            capture.response_started ? "true" : "false",
            disposition == AsyncHttpDisposition::kComplete
                ? "COMPLETE"
                : (disposition == AsyncHttpDisposition::kRetry ? "RETRY" : "FAIL"));

        if (attempts == 1U || (disposition == AsyncHttpDisposition::kRetry &&
                              (retries + 1U) % 20U == 0U)) {
            log_tls_heap_state("spark_http_transport", "voice_upload_progress");
        }

        if (disposition == AsyncHttpDisposition::kComplete) {
            result.esp_error = ESP_OK;
            result.status = esp_http_client_get_status_code(client);
            result.response_bytes = capture.length;
            if (capture.overflow) {
                result.error = DeviceHttpError::kResponseTooLarge;
            }
            complete = result.error == DeviceHttpError::kNone;
            break;
        }
        if (disposition == AsyncHttpDisposition::kRetry) {
            ++retries;
            vTaskDelay(1);
            continue;
        }

        result.esp_error = perform_error;
        log_tls_heap_state("spark_http_transport", "voice_upload_failed");
        capture_tls_error(client, result);
        result.error = classify_transport_error(result.esp_error, result.tls_error);
        break;
    }

    if (!complete) {
        log_tls_heap_state("spark_http_transport", "voice_upload_exit_failure");
    }
    const esp_err_t close_error = esp_http_client_close(client);
    const esp_err_t cleanup_error = esp_http_client_cleanup(client);
    log_tls_heap_state("spark_http_transport", "voice_after_http_cleanup");
    ESP_LOGI(
        "spark_http_transport",
        "VOICE_UPLOAD_CLEANUP complete=%s close=%s cleanup=%s total=%u "
        "attempts=%u retries=%u status=%d responseBytes=%u elapsedMs=%lld",
        complete ? "true" : "false",
        esp_err_to_name(close_error),
        esp_err_to_name(cleanup_error),
        static_cast<unsigned>(total_bytes),
        attempts,
        retries,
        result.status,
        static_cast<unsigned>(result.response_bytes),
        static_cast<long long>((esp_timer_get_time() - upload_started_us) / 1000LL));
    return result;
}

const char* DeviceHttpTransport::error_name(DeviceHttpError error)
{
    switch (error) {
        case DeviceHttpError::kNone: return "none";
        case DeviceHttpError::kWifiUnavailable: return "wifi unavailable";
        case DeviceHttpError::kAuthUnavailable: return "device token unavailable";
        case DeviceHttpError::kNoMemory: return "no memory";
        case DeviceHttpError::kInvalidArgument: return "invalid argument";
        case DeviceHttpError::kDns: return "DNS error";
        case DeviceHttpError::kTls: return "TLS error";
        case DeviceHttpError::kConnectTimeout: return "connect timeout";
        case DeviceHttpError::kHttpTimeout: return "HTTP timeout";
        case DeviceHttpError::kConnection: return "connection error";
        case DeviceHttpError::kWrite: return "HTTP write error";
        case DeviceHttpError::kRead: return "HTTP read error";
        case DeviceHttpError::kResponseTooLarge: return "response too large";
        case DeviceHttpError::kCancelled: return "cancelled";
    }
    return "unknown";
}

}  // namespace spark::network
