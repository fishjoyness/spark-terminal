#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "audio/audio_input.h"
#include "app/voice_recording_limits.h"

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace spark::app {

enum class VoiceCaptureError : std::uint8_t {
    kNone,
    kAmpMute,
    kPsramAllocation,
    kAudioInputInit,
    kRxError,
    kPersistentRxTimeout,
    kBufferOverflow,
    kRxShutdown,
};

enum class VoiceCaptureStep : std::uint8_t {
    kContinue,
    kMaxDuration,
    kError,
};

struct VoiceRecordingSummary {
    std::uint32_t duration_ms = 0U;
    std::size_t bytes = 0U;
    std::uint32_t rms = 0U;
    std::uint32_t peak = 0U;
};

struct VoiceLevelMetrics {
    std::uint32_t rms = 0U;
    std::uint32_t peak = 0U;
};

// Plain ownership token passed through a FreeRTOS queue. Storage includes a
// 44-byte WAV-header prefix followed by PCM samples, eliminating a second full
// recording-sized staging buffer. The holder owning non-null storage must keep
// it alive for the entire asynchronous upload and release it exactly once.
struct VoicePcmBuffer {
    std::uint8_t* storage = nullptr;
    std::size_t storage_bytes = 0U;
    std::int16_t* samples = nullptr;
    std::size_t bytes = 0U;
};

class VoiceRecorder {
public:
    static constexpr std::uint32_t kSampleRate = voice_recording_limits::kSampleRate;
    static constexpr std::uint32_t kMaxDurationMs = voice_recording_limits::kMaxDurationMs;
    static constexpr std::size_t kMaxSampleCount = voice_recording_limits::kMaxSampleCount;
    static constexpr std::size_t kBufferBytes = voice_recording_limits::kMaximumPcmBytes;
    static constexpr std::size_t kWavHeaderBytes = 44U;
    static constexpr std::size_t kStorageBytes = kWavHeaderBytes + kBufferBytes;
    static constexpr std::uint32_t kCaptureTaskStackBytes = 4096U;
    static constexpr UBaseType_t kCaptureTaskPriority = 8U;

    VoiceRecorder() = default;
    ~VoiceRecorder();

    VoiceRecorder(const VoiceRecorder&) = delete;
    VoiceRecorder& operator=(const VoiceRecorder&) = delete;

    esp_err_t start();
    VoiceCaptureStep capture_step();
    esp_err_t submit(VoiceRecordingSummary* summary, VoicePcmBuffer* pcm);
    esp_err_t cancel();
    static esp_err_t ensure_amp_muted();

    bool active() const;
    std::uint32_t elapsed_ms() const;
    VoiceLevelMetrics level_metrics() const;
    VoiceCaptureError last_error() const;
    esp_err_t last_esp_error() const;

    static const char* error_name(VoiceCaptureError error);

private:
    enum class CaptureTaskState : std::uint8_t {
        kIdle,
        kStarting,
        kRunning,
        kStopped,
        kMaxDuration,
        kError,
    };

    static constexpr std::size_t kFramesPerRead = 256U;
    static constexpr std::uint32_t kReadTimeoutMs = 20U;
    static constexpr std::uint32_t kPersistentTimeoutCount = 5U;
    static constexpr std::uint32_t kTaskStartTimeoutMs = 2000U;
    static constexpr std::uint32_t kTaskStopTimeoutMs = 1000U;

    static std::int16_t sample24_to_pcm16(std::int32_t sample24);
    static void capture_task_entry(void* context);
    void capture_loop();
    VoiceCaptureStep capture_once();
    bool wait_for_task_start();
    bool stop_capture_task();
    esp_err_t stop_capture(VoiceRecordingSummary* summary, VoicePcmBuffer* pcm);
    void release_buffer();
    void set_error(VoiceCaptureError error, esp_err_t esp_error);

    audio::AudioInput input_;
    std::array<audio::AudioInput::StereoFrame, kFramesPerRead> frames_{};
    std::uint8_t* recording_storage_ = nullptr;
    std::int16_t* recording_ = nullptr;
    std::size_t sample_count_ = 0U;
    std::uint64_t sum_squares_ = 0U;
    std::int64_t sum_ = 0;
    std::uint32_t peak_ = 0U;
    std::atomic<std::uint32_t> recent_rms_{0U};
    std::atomic<std::uint32_t> recent_peak_{0U};
    std::uint32_t consecutive_timeouts_ = 0U;
    std::atomic<std::int64_t> started_us_{0};
    std::atomic<std::int64_t> ended_us_{0};
    std::atomic<bool> active_{false};
    std::atomic<bool> task_running_{false};
    std::atomic<bool> stop_requested_{false};
    std::atomic<CaptureTaskState> task_state_{CaptureTaskState::kIdle};
    std::atomic<VoiceCaptureError> last_error_{VoiceCaptureError::kNone};
    std::atomic<esp_err_t> last_esp_error_{ESP_OK};
    TaskHandle_t task_handle_ = nullptr;
};

static_assert(VoiceRecorder::kMaxSampleCount == 720000U);
static_assert(VoiceRecorder::kBufferBytes == 1440000U);

}  // namespace spark::app
