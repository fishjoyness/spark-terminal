#include "app/voice_recorder.h"

#include <algorithm>
#include <cmath>

#include "pins.h"

#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "network/tls_heap_diagnostics.h"

namespace spark::app {
namespace {

constexpr char kTag[] = "voice_recorder";

void log_capture_heap_state(const char* stage)
{
    network::log_tls_heap_state(kTag, stage);
    ESP_LOGI(
        kTag,
        "VOICE_CAPTURE_STACK stage=%s stackHwm=%u",
        stage,
        static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
}

}  // namespace

VoiceRecorder::~VoiceRecorder()
{
    cancel();
}

esp_err_t VoiceRecorder::ensure_amp_muted()
{
    const gpio_config_t configuration{
        .pin_bit_mask = 1ULL << static_cast<unsigned>(pins::kAmpSd),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    const esp_err_t configure_error = gpio_config(&configuration);
    if (configure_error != ESP_OK) return configure_error;
    return gpio_set_level(pins::kAmpSd, 0);
}

std::int16_t VoiceRecorder::sample24_to_pcm16(std::int32_t sample24)
{
    const std::int32_t scaled = sample24 / 256;
    return static_cast<std::int16_t>(
        std::clamp<std::int32_t>(scaled, INT16_MIN, INT16_MAX));
}

void VoiceRecorder::set_error(VoiceCaptureError error, esp_err_t esp_error)
{
    last_error_.store(error, std::memory_order_release);
    last_esp_error_.store(esp_error, std::memory_order_release);
}

esp_err_t VoiceRecorder::start()
{
    if (active_.load(std::memory_order_acquire) || recording_storage_ != nullptr) {
        const esp_err_t cleanup_error = cancel();
        if (cleanup_error != ESP_OK) return cleanup_error;
    }

    set_error(VoiceCaptureError::kNone, ESP_OK);
    const esp_err_t mute_error = ensure_amp_muted();
    if (mute_error != ESP_OK) {
        set_error(VoiceCaptureError::kAmpMute, mute_error);
        return mute_error;
    }

    recording_storage_ = static_cast<std::uint8_t*>(
        heap_caps_malloc(kStorageBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (recording_storage_ == nullptr) {
        set_error(VoiceCaptureError::kPsramAllocation, ESP_ERR_NO_MEM);
        return ESP_ERR_NO_MEM;
    }
    recording_ = reinterpret_cast<std::int16_t*>(
        recording_storage_ + kWavHeaderBytes);

    sample_count_ = 0U;
    sum_squares_ = 0U;
    sum_ = 0;
    peak_ = 0U;
    recent_rms_.store(0U, std::memory_order_relaxed);
    recent_peak_.store(0U, std::memory_order_relaxed);
    consecutive_timeouts_ = 0U;
    started_us_.store(0, std::memory_order_relaxed);
    ended_us_.store(0, std::memory_order_relaxed);
    stop_requested_.store(false, std::memory_order_relaxed);
    task_state_.store(CaptureTaskState::kStarting, std::memory_order_release);
    task_running_.store(true, std::memory_order_release);

    log_capture_heap_state("before_task_create");
    const BaseType_t created = xTaskCreatePinnedToCore(
        capture_task_entry,
        "voice_capture",
        kCaptureTaskStackBytes,
        this,
        kCaptureTaskPriority,
        &task_handle_,
        tskNO_AFFINITY);
    if (created != pdPASS) {
        task_running_.store(false, std::memory_order_release);
        task_handle_ = nullptr;
        task_state_.store(CaptureTaskState::kError, std::memory_order_release);
        release_buffer();
        set_error(VoiceCaptureError::kAudioInputInit, ESP_ERR_NO_MEM);
        return ESP_ERR_NO_MEM;
    }
    if (!wait_for_task_start()) {
        stop_requested_.store(true, std::memory_order_release);
        stop_capture_task();
        release_buffer();
        return last_esp_error();
    }
    return ESP_OK;
}

VoiceCaptureStep VoiceRecorder::capture_step()
{
    if (!active_.load(std::memory_order_acquire) || recording_ == nullptr) {
        set_error(VoiceCaptureError::kRxError, ESP_ERR_INVALID_STATE);
        return VoiceCaptureStep::kError;
    }

    switch (task_state_.load(std::memory_order_acquire)) {
        case CaptureTaskState::kMaxDuration: return VoiceCaptureStep::kMaxDuration;
        case CaptureTaskState::kError: return VoiceCaptureStep::kError;
        case CaptureTaskState::kIdle:
        case CaptureTaskState::kStarting:
        case CaptureTaskState::kRunning:
        case CaptureTaskState::kStopped:
            return VoiceCaptureStep::kContinue;
    }
    return VoiceCaptureStep::kError;
}

void VoiceRecorder::capture_task_entry(void* context)
{
    auto* recorder = static_cast<VoiceRecorder*>(context);
    recorder->capture_loop();
    recorder->task_handle_ = nullptr;
    recorder->task_running_.store(false, std::memory_order_release);
    vTaskDelete(nullptr);
}

bool VoiceRecorder::wait_for_task_start()
{
    const TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(kTaskStartTimeoutMs);
    while (task_state_.load(std::memory_order_acquire) == CaptureTaskState::kStarting &&
           xTaskGetTickCount() < deadline) {
        vTaskDelay(1);
    }
    return task_state_.load(std::memory_order_acquire) == CaptureTaskState::kRunning;
}

bool VoiceRecorder::stop_capture_task()
{
    stop_requested_.store(true, std::memory_order_release);
    const TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(kTaskStopTimeoutMs);
    while (task_running_.load(std::memory_order_acquire) &&
           xTaskGetTickCount() < deadline) {
        vTaskDelay(1);
    }
    if (task_running_.load(std::memory_order_acquire)) {
        set_error(VoiceCaptureError::kRxShutdown, ESP_ERR_TIMEOUT);
        return false;
    }
    // A dynamically allocated FreeRTOS task releases its stack through the
    // Idle task after self-deletion. Yield before any later on-demand TX task
    // is created so the 4 KB capture stack is reclaimable first.
    vTaskDelay(2);
    log_capture_heap_state("after_task_release");
    return true;
}

void VoiceRecorder::capture_loop()
{
    // This task is the sole owner of the I2S RX channel and PCM writes. UI
    // rendering can block independently without starving the DMA reader.
    log_capture_heap_state("before_i2s_rx_init");
    esp_err_t error = input_.deinit();
    if (error == ESP_OK) error = input_.init();
    log_capture_heap_state(error == ESP_OK
        ? "after_i2s_rx_init" : "i2s_rx_init_failed");
    if (error != ESP_OK) {
        set_error(VoiceCaptureError::kAudioInputInit, error);
        task_state_.store(CaptureTaskState::kError, std::memory_order_release);
        return;
    }

    started_us_.store(esp_timer_get_time(), std::memory_order_release);
    active_.store(true, std::memory_order_release);
    task_state_.store(CaptureTaskState::kRunning, std::memory_order_release);

    while (!stop_requested_.load(std::memory_order_acquire)) {
        const VoiceCaptureStep step = capture_once();
        if (step == VoiceCaptureStep::kContinue) continue;
        task_state_.store(
            step == VoiceCaptureStep::kMaxDuration
                ? CaptureTaskState::kMaxDuration
                : CaptureTaskState::kError,
            std::memory_order_release);
        break;
    }

    ended_us_.store(esp_timer_get_time(), std::memory_order_release);
    const esp_err_t stop_error = input_.stop();
    const esp_err_t deinit_error = input_.deinit();
    const esp_err_t mute_error = ensure_amp_muted();
    error = stop_error;
    if (error == ESP_OK) error = deinit_error;
    if (error == ESP_OK) error = mute_error;
    if (error != ESP_OK) {
        set_error(VoiceCaptureError::kRxShutdown, error);
        task_state_.store(CaptureTaskState::kError, std::memory_order_release);
    } else if (task_state_.load(std::memory_order_acquire) == CaptureTaskState::kRunning) {
        task_state_.store(CaptureTaskState::kStopped, std::memory_order_release);
    }
    ESP_LOGI(
        kTag,
        "VOICE_I2S_RX_RELEASED stop=%s deinit=%s mute=%s AMP_SD=LOW",
        esp_err_to_name(stop_error),
        esp_err_to_name(deinit_error),
        esp_err_to_name(mute_error));
    ESP_LOGI(
        kTag,
        "VOICE_CAPTURE_TASK_STOP samples=%u stack_hwm=%u state=%u",
        static_cast<unsigned>(sample_count_),
        static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)),
        static_cast<unsigned>(task_state_.load(std::memory_order_relaxed)));
    log_capture_heap_state("after_i2s_rx_release");
}

VoiceCaptureStep VoiceRecorder::capture_once()
{

    if (elapsed_ms() >= kMaxDurationMs || sample_count_ == kMaxSampleCount) {
        return VoiceCaptureStep::kMaxDuration;
    }

    const std::size_t remaining = kMaxSampleCount - sample_count_;
    if (remaining == 0U) return VoiceCaptureStep::kMaxDuration;
    const std::size_t requested = std::min(remaining, frames_.size());
    std::size_t frames_read = 0U;
    const esp_err_t read_error = input_.read_frames(
        frames_.data(), requested, &frames_read, kReadTimeoutMs);

    if (read_error == ESP_ERR_TIMEOUT) {
        ++consecutive_timeouts_;
        if (consecutive_timeouts_ >= kPersistentTimeoutCount) {
            set_error(VoiceCaptureError::kPersistentRxTimeout, read_error);
            return VoiceCaptureStep::kError;
        }
        return VoiceCaptureStep::kContinue;
    }
    if (read_error != ESP_OK) {
        set_error(VoiceCaptureError::kRxError, read_error);
        return VoiceCaptureStep::kError;
    }
    consecutive_timeouts_ = 0U;

    if (frames_read == 0U || frames_read > remaining) {
        set_error(VoiceCaptureError::kBufferOverflow, ESP_ERR_INVALID_SIZE);
        return VoiceCaptureStep::kError;
    }

    std::int64_t batch_sum = 0;
    std::uint64_t batch_sum_squares = 0U;
    std::uint32_t batch_peak = 0U;
    for (std::size_t index = 0U; index < frames_read; ++index) {
        const std::int32_t sample24 =
            audio::AudioInput::decode_sample24(frames_[index].left);
        const std::int16_t pcm = sample24_to_pcm16(sample24);
        recording_[sample_count_++] = pcm;

        const std::int64_t value = pcm;
        const std::uint32_t magnitude = static_cast<std::uint32_t>(
            value < 0 ? -value : value);
        sum_ += value;
        sum_squares_ += static_cast<std::uint64_t>(value * value);
        peak_ = std::max(peak_, magnitude);
        batch_sum += value;
        batch_sum_squares += static_cast<std::uint64_t>(value * value);
        batch_peak = std::max(batch_peak, magnitude);
    }

    const double batch_mean = static_cast<double>(batch_sum) /
        static_cast<double>(frames_read);
    const double batch_mean_square = static_cast<double>(batch_sum_squares) /
        static_cast<double>(frames_read);
    const std::uint32_t batch_rms = static_cast<std::uint32_t>(std::lround(
        std::sqrt(std::max(0.0, batch_mean_square - batch_mean * batch_mean))));
    const std::uint32_t previous_rms = recent_rms_.load(std::memory_order_relaxed);
    const std::uint32_t previous_peak = recent_peak_.load(std::memory_order_relaxed);
    recent_rms_.store(previous_rms == 0U
        ? batch_rms
        : (previous_rms * 3U + batch_rms) / 4U,
        std::memory_order_release);
    recent_peak_.store(
        std::max(batch_peak, previous_peak * 3U / 4U),
        std::memory_order_release);

    return elapsed_ms() >= kMaxDurationMs || sample_count_ == kMaxSampleCount
        ? VoiceCaptureStep::kMaxDuration
        : VoiceCaptureStep::kContinue;
}

esp_err_t VoiceRecorder::stop_capture(
    VoiceRecordingSummary* summary,
    VoicePcmBuffer* pcm)
{
    if (pcm != nullptr) *pcm = {};
    if (!stop_capture_task()) return ESP_ERR_TIMEOUT;
    const std::uint32_t measured_duration_ms = elapsed_ms();
    if (task_state_.load(std::memory_order_acquire) == CaptureTaskState::kError) {
        const esp_err_t error = last_esp_error();
        active_.store(false, std::memory_order_release);
        release_buffer();
        return error;
    }

    if (summary != nullptr) {
        summary->duration_ms = std::min(measured_duration_ms, kMaxDurationMs);
        summary->bytes = sample_count_ * sizeof(std::int16_t);
        summary->peak = peak_;
        if (sample_count_ > 0U) {
            const double mean = static_cast<double>(sum_) /
                static_cast<double>(sample_count_);
            const double mean_square = static_cast<double>(sum_squares_) /
                static_cast<double>(sample_count_);
            const double variance = std::max(0.0, mean_square - mean * mean);
            summary->rms = static_cast<std::uint32_t>(
                std::lround(std::sqrt(variance)));
        }
    }

    active_.store(false, std::memory_order_release);

    esp_err_t result = ESP_OK;
    if (pcm != nullptr) {
        pcm->storage = recording_storage_;
        pcm->storage_bytes = kStorageBytes;
        pcm->samples = recording_;
        pcm->bytes = sample_count_ * sizeof(std::int16_t);
        recording_storage_ = nullptr;
        recording_ = nullptr;
    } else {
        release_buffer();
    }
    sample_count_ = 0U;
    sum_squares_ = 0U;
    sum_ = 0;
    peak_ = 0U;
    recent_rms_.store(0U, std::memory_order_relaxed);
    recent_peak_.store(0U, std::memory_order_relaxed);
    consecutive_timeouts_ = 0U;
    started_us_.store(0, std::memory_order_relaxed);
    ended_us_.store(0, std::memory_order_relaxed);
    stop_requested_.store(false, std::memory_order_relaxed);
    task_state_.store(CaptureTaskState::kIdle, std::memory_order_release);
    if (result != ESP_OK) set_error(VoiceCaptureError::kRxShutdown, result);
    return result;
}

esp_err_t VoiceRecorder::submit(
    VoiceRecordingSummary* summary,
    VoicePcmBuffer* pcm)
{
    if (!active_.load(std::memory_order_acquire) || summary == nullptr || pcm == nullptr) {
        return ESP_ERR_INVALID_STATE;
    }
    return stop_capture(summary, pcm);
}

esp_err_t VoiceRecorder::cancel()
{
    if (!active_.load(std::memory_order_acquire) && recording_storage_ == nullptr) {
        return ensure_amp_muted();
    }
    return stop_capture(nullptr, nullptr);
}

void VoiceRecorder::release_buffer()
{
    if (recording_storage_ != nullptr) {
        heap_caps_free(recording_storage_);
        recording_storage_ = nullptr;
    }
    recording_ = nullptr;
}

bool VoiceRecorder::active() const
{
    return active_.load(std::memory_order_acquire);
}

std::uint32_t VoiceRecorder::elapsed_ms() const
{
    if (!active_.load(std::memory_order_acquire)) return 0U;
    const std::int64_t started_us = started_us_.load(std::memory_order_acquire);
    if (started_us <= 0) return 0U;
    const std::int64_t ended_us = ended_us_.load(std::memory_order_acquire);
    const std::int64_t elapsed_us =
        (ended_us > started_us ? ended_us : esp_timer_get_time()) - started_us;
    return elapsed_us > 0
        ? static_cast<std::uint32_t>(elapsed_us / 1000LL)
        : 0U;
}

VoiceLevelMetrics VoiceRecorder::level_metrics() const
{
    return {
        recent_rms_.load(std::memory_order_acquire),
        recent_peak_.load(std::memory_order_acquire),
    };
}

VoiceCaptureError VoiceRecorder::last_error() const
{
    return last_error_.load(std::memory_order_acquire);
}

esp_err_t VoiceRecorder::last_esp_error() const
{
    return last_esp_error_.load(std::memory_order_acquire);
}

const char* VoiceRecorder::error_name(VoiceCaptureError error)
{
    switch (error) {
        case VoiceCaptureError::kNone: return "none";
        case VoiceCaptureError::kAmpMute: return "AMP mute failed";
        case VoiceCaptureError::kPsramAllocation: return "PSRAM allocation failed";
        case VoiceCaptureError::kAudioInputInit: return "AudioInput init failed";
        case VoiceCaptureError::kRxError: return "I2S RX error";
        case VoiceCaptureError::kPersistentRxTimeout: return "persistent RX timeout";
        case VoiceCaptureError::kBufferOverflow: return "recording buffer overflow";
        case VoiceCaptureError::kRxShutdown: return "I2S RX stop/deinit failed";
    }
    return "unknown voice capture error";
}

}  // namespace spark::app
