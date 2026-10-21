#pragma once

#include <cstddef>
#include <cstdint>

#include "esp_err.h"
#include "app/voice_recording_limits.h"

namespace spark::network {

enum class DeviceHttpMethod : std::uint8_t {
    kGet,
    kPost,
};

enum class DeviceHttpError : std::uint8_t {
    kNone,
    kWifiUnavailable,
    kAuthUnavailable,
    kNoMemory,
    kInvalidArgument,
    kDns,
    kTls,
    kConnectTimeout,
    kHttpTimeout,
    kConnection,
    kWrite,
    kRead,
    kResponseTooLarge,
    kCancelled,
};

struct DeviceHttpResult {
    DeviceHttpError error = DeviceHttpError::kNone;
    esp_err_t esp_error = ESP_OK;
    esp_err_t tls_error = ESP_OK;
    int tls_detail = 0;
    int tls_flags = 0;
    int status = 0;
    std::size_t response_bytes = 0U;
};

// Thin shared device transport: official HTTPS base URL, certificate bundle,
// NVS device token, Device authorization and bounded response handling.
class DeviceHttpTransport {
public:
    static constexpr const char* kBaseUrl = "https://api.spark.yelujoy.cn";
    // Keep the same firmware identity already used by DEVICE_API connectivity.
    static constexpr const char* kFirmwareVersion = "0.1.1";
    // The backend voice turn may legitimately take up to 45 seconds. This is
    // the response-header deadline used after the WAV upload has completed.
    static constexpr int kVoiceResponseTimeoutMs = 50000;
    static constexpr std::size_t kMaximumPcmBytes =
        spark::app::voice_recording_limits::kMaximumPcmBytes;
    static constexpr std::size_t kMaximumResponseAudioBytes = 2400000U;

    DeviceHttpResult json_request(
        DeviceHttpMethod method,
        const char* path,
        const char* json_body,
        char* response,
        std::size_t response_capacity) const;

    DeviceHttpResult stream_wav(
        const char* path,
        const char* utterance_id,
        std::uint64_t sequence,
        const std::uint8_t* wav,
        std::size_t wav_bytes,
        char* response,
        std::size_t response_capacity,
        const std::uint32_t* cancelled_generation,
        std::uint32_t generation) const;

    DeviceHttpResult binary_get(
        const char* path,
        std::uint8_t* response,
        std::size_t response_capacity,
        const std::uint32_t* cancelled_generation,
        std::uint32_t generation) const;

    static const char* error_name(DeviceHttpError error);
};

}  // namespace spark::network
