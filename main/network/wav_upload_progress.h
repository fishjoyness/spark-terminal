#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace spark::network {

enum class WavUploadStage : std::uint8_t {
    kOpen,
    kHeader,
    kPcm,
    kAwaitResponse,
};

enum class AsyncHttpDisposition : std::uint8_t {
    kComplete,
    kRetry,
    kFailure,
};

constexpr AsyncHttpDisposition classify_async_http_result(
    int perform_result,
    int success_result,
    int retry_result)
{
    if (perform_result == success_result) return AsyncHttpDisposition::kComplete;
    if (perform_result == retry_result) return AsyncHttpDisposition::kRetry;
    return AsyncHttpDisposition::kFailure;
}

class AsyncUploadDeadline {
public:
    AsyncUploadDeadline(std::uint64_t started_ms, std::uint64_t duration_ms)
        : deadline_ms_(started_ms + duration_ms)
    {
    }

    bool expired(std::uint64_t now_ms) const { return now_ms >= deadline_ms_; }
    std::uint64_t deadline_ms() const { return deadline_ms_; }

private:
    std::uint64_t deadline_ms_ = 0U;
};

constexpr const char* wav_upload_stage_name(WavUploadStage stage)
{
    switch (stage) {
        case WavUploadStage::kOpen: return "OPEN";
        case WavUploadStage::kHeader: return "WAV_HEADER";
        case WavUploadStage::kPcm: return "PCM";
        case WavUploadStage::kAwaitResponse: return "AWAIT_RESPONSE";
    }
    return "UNKNOWN";
}

class WavUploadProgress {
public:
    static constexpr std::size_t kLogIntervalBytes = 64U * 1024U;

    explicit WavUploadProgress(std::size_t total_bytes)
        : total_bytes_(total_bytes),
          next_log_bytes_(std::min(kLogIntervalBytes, total_bytes))
    {
    }

    void set_stage(WavUploadStage stage) { stage_ = stage; }

    bool record_written(std::size_t bytes)
    {
        sent_bytes_ = std::min(total_bytes_, sent_bytes_ + bytes);
        if (sent_bytes_ < next_log_bytes_ && sent_bytes_ != total_bytes_) return false;
        while (next_log_bytes_ < sent_bytes_ && next_log_bytes_ < total_bytes_) {
            next_log_bytes_ = std::min(total_bytes_, next_log_bytes_ + kLogIntervalBytes);
        }
        if (next_log_bytes_ == sent_bytes_ && next_log_bytes_ < total_bytes_) {
            next_log_bytes_ = std::min(total_bytes_, next_log_bytes_ + kLogIntervalBytes);
        }
        return true;
    }

    void record_failure(std::size_t requested, int write_return)
    {
        failed_requested_bytes_ = requested;
        write_return_ = write_return;
    }

    WavUploadStage stage() const { return stage_; }
    std::size_t sent_bytes() const { return sent_bytes_; }
    std::size_t total_bytes() const { return total_bytes_; }
    std::size_t failed_requested_bytes() const { return failed_requested_bytes_; }
    int write_return() const { return write_return_; }
    bool complete() const { return sent_bytes_ == total_bytes_; }

private:
    WavUploadStage stage_ = WavUploadStage::kOpen;
    std::size_t sent_bytes_ = 0U;
    std::size_t total_bytes_ = 0U;
    std::size_t next_log_bytes_ = 0U;
    std::size_t failed_requested_bytes_ = 0U;
    int write_return_ = 0;
};

}  // namespace spark::network
