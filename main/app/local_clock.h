#pragma once

#include <cstddef>
#include <cstdint>

namespace spark::app {

// Backend serverTime is authoritative when available. Before binding (or while
// the backend is unavailable), a system clock calibrated by SNTP is used. The
// firmware configure time plus ESP monotonic time remains the final fallback.
class LocalClock {
public:
    bool set_server_time(const char* iso8601, int64_t monotonic_us);

    bool refresh(
        int64_t monotonic_us,
        char* date_and_weekday,
        std::size_t date_size,
        char* time,
        std::size_t time_size);

    bool format_iso8601(
        int64_t monotonic_us,
        char* output,
        std::size_t output_size) const;

    int shanghai_hour_at(int64_t monotonic_us) const;
    bool elapsed_seconds_since(
        const char* iso8601,
        int64_t monotonic_us,
        std::uint32_t& output) const;
    int64_t utc_seconds_at(int64_t monotonic_us) const;

    const char* source_name() const;

private:
    int64_t last_minute_key_ = -1;
    int64_t authoritative_epoch_utc_ = 0;
    int64_t authoritative_anchor_us_ = 0;
    bool authoritative_ = false;
};

}  // namespace spark::app
