#pragma once

#include <cstddef>
#include <cstdint>

#include "app/voice_recorder.h"
#include "audio/pcm_playback_buffer.h"
#include "network/device_http_transport.h"

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

namespace spark::network {

// Product responses live in PSRAM and move by ownership from the HTTP worker
// to LocalApp. This is a safety ceiling, not a fixed UI buffer.
inline constexpr std::size_t kVoiceResponseTextMaximumBytes = 16U * 1024U;

enum class VoiceRequestError : std::uint8_t {
    kNone,
    kWifiUnavailable,
    kDns,
    kTls,
    kConnectTimeout,
    kHttpTimeout,
    kHttp4xx,
    kHttp5xx,
    kAuth,
    kProviderUnavailable,
    kFreeQuotaExhausted,
    kSession,
    kSequence,
    kWav,
    kResponseInvalid,
    kResponseRead,
    kResponseJson,
    kResponseEnvelope,
    kResponseSessionMismatch,
    kResponseUtteranceMismatch,
    kResponseSequenceMismatch,
    kResponseFields,
    kResponseAudio,
    kNoMemory,
    kTransport,
    kCancelled,
};

enum class VoiceDeviceCommandType : std::uint8_t {
    kNone,
    kStartTimer,
    kStartFocus,
    kStopFocus,
    kSetAlarm,
    kCancelAlarm,
    kCancelAllAlarms,
    kRequestDeepSleep,
};

struct VoiceDeviceCommand {
    VoiceDeviceCommandType type = VoiceDeviceCommandType::kNone;
    std::uint16_t timer_minutes = 0U;
    char subject_code[41]{};
    char activity_code[81]{};
    char alarm_time[6]{};
    char alarm_recurrence[8]{};
    char alarm_date[11]{};
    std::uint8_t alarm_weekday_mask = 0U;
    char alarm_label[49]{};
};

struct VoiceWorkerResult {
    std::uint32_t generation = 0U;
    bool success = false;
    VoiceRequestError error = VoiceRequestError::kNone;
    int http_status = 0;
    std::uint64_t sequence = 0U;
    char session_id[37]{};
    char conversation_id[37]{};
    char utterance_id[37]{};
    char response_id[37]{};
    char transcript[192]{};
    char* text = nullptr;
    std::size_t text_received_bytes = 0U;
    std::size_t text_stored_bytes = 0U;
    std::size_t text_codepoints = 0U;
    bool text_truncated = false;
    char audio_content_type[64]{};
    char effective_mode[24]{};
    VoiceDeviceCommand device_command{};
    audio::PcmPlaybackBuffer audio{};
};

class VoiceRequestWorker {
public:
    static constexpr std::uint32_t kTaskStackBytes = 12288U;
    static constexpr std::size_t kJsonResponseCapacity = 32U * 1024U;

    bool start();
    bool submit(
        app::VoicePcmBuffer* pcm,
        const app::VoiceRecordingSummary& summary,
        std::uint32_t generation);
    void cancel_generation(std::uint32_t generation);
    void cancel_active_response(const char* response_id);
    bool poll(VoiceWorkerResult* result);
    bool has_pending_pcm() const;

    static void release_pcm(app::VoicePcmBuffer* pcm);
    static void release_result(VoiceWorkerResult* result);
    static const char* error_log_name(VoiceRequestError error);
    static const char* error_ui_detail(VoiceRequestError error);

private:
    struct Request {
        app::VoicePcmBuffer pcm{};
        app::VoiceRecordingSummary summary{};
        std::uint32_t generation = 0U;
    };

    struct Session {
        bool valid = false;
        char session_id[37]{};
        char conversation_id[37]{};
        char expires_at[40]{};
        char effective_mode[24]{};
        std::uint64_t next_sequence = 0U;
        std::int64_t created_us = 0;
    };

    struct CancelRequest {
        char response_id[37]{};
    };

    static void task_entry(void* context);
    static void shared_worker_entry(void* context);
    [[noreturn]] void task_loop();
    void process_queued_work(TickType_t wait_ticks);
    VoiceWorkerResult process(const Request& request);
    bool ensure_session(const Request& request, VoiceWorkerResult& result);
    bool check_capabilities(const Request& request, VoiceWorkerResult& result);
    bool create_session(const Request& request, VoiceWorkerResult& result);
    void invalidate_session();
    bool generation_cancelled(std::uint32_t generation) const;
    void process_cancel(const CancelRequest& request);

    DeviceHttpTransport transport_;
    QueueHandle_t request_queue_ = nullptr;
    QueueHandle_t result_queue_ = nullptr;
    QueueHandle_t cancel_queue_ = nullptr;
    TaskHandle_t task_ = nullptr;
    bool shared_worker_ = false;
    char* response_buffer_ = nullptr;
    Session session_{};
    std::uint32_t cancelled_generation_ = 0U;
    std::uint32_t session_invalidation_requested_ = 0U;
    std::uint32_t pending_pcm_ = 0U;
};

}  // namespace spark::network
