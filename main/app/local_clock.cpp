#include "app/local_clock.h"

#include <cstdio>
#include <ctime>

#ifndef SPARK_BUILD_EPOCH_UTC
#error "SPARK_BUILD_EPOCH_UTC must be supplied by main/CMakeLists.txt"
#endif

namespace spark::app {
namespace {

constexpr int64_t kShanghaiUtcOffsetSeconds = 8LL * 60LL * 60LL;
constexpr std::time_t kMinimumTrustedSystemEpoch = 1577836800;  // 2020-01-01 UTC
constexpr const char* kWeekdays[] = {
    "周日", "周一", "周二", "周三", "周四", "周五", "周六",
};

bool parse_two_digits(const char*& cursor, int& value)
{
    if (cursor[0] < '0' || cursor[0] > '9' ||
        cursor[1] < '0' || cursor[1] > '9') {
        return false;
    }
    value = (cursor[0] - '0') * 10 + (cursor[1] - '0');
    cursor += 2;
    return true;
}

bool consume(const char*& cursor, char expected)
{
    if (*cursor != expected) return false;
    ++cursor;
    return true;
}

void utc_calendar(std::time_t seconds, std::tm& output)
{
#ifdef _WIN32
    gmtime_s(&output, &seconds);
#else
    gmtime_r(&seconds, &output);
#endif
}

bool trusted_system_utc(std::time_t& output)
{
#ifdef ESP_PLATFORM
    output = std::time(nullptr);
    return output >= kMinimumTrustedSystemEpoch;
#else
    (void)output;
    return false;
#endif
}

// Howard Hinnant's civil calendar conversion, adapted to return the number of
// days since 1970-01-01 without depending on the C library timezone setting.
constexpr int64_t days_from_civil(int year, unsigned month, unsigned day)
{
    year -= month <= 2U;
    const int era = (year >= 0 ? year : year - 399) / 400;
    const unsigned year_of_era = static_cast<unsigned>(year - era * 400);
    const unsigned adjusted_month = static_cast<unsigned>(
        static_cast<int>(month) + (month > 2U ? -3 : 9));
    const unsigned day_of_year =
        (153U * adjusted_month + 2U) / 5U + day - 1U;
    const unsigned day_of_era =
        year_of_era * 365U + year_of_era / 4U - year_of_era / 100U + day_of_year;
    return static_cast<int64_t>(era) * 146097LL +
           static_cast<int64_t>(day_of_era) - 719468LL;
}

}  // namespace

int64_t LocalClock::utc_seconds_at(int64_t monotonic_us) const
{
    if (authoritative_) {
        return authoritative_epoch_utc_ +
               (monotonic_us - authoritative_anchor_us_) / 1000000LL;
    }
    std::time_t system_utc = 0;
    if (trusted_system_utc(system_utc)) {
        return static_cast<int64_t>(system_utc);
    }
    return static_cast<int64_t>(SPARK_BUILD_EPOCH_UTC) + monotonic_us / 1000000LL;
}

bool LocalClock::set_server_time(const char* iso8601, int64_t monotonic_us)
{
    if (iso8601 == nullptr) {
        return false;
    }

    const char* cursor = iso8601;
    int year = 0;
    int month = 0;
    int day = 0;
    int hour = 0;
    int minute = 0;
    int second = 0;
    char offset_sign = '+';
    int offset_hour = 0;
    int offset_minute = 0;
    for (int index = 0; index < 4; ++index) {
        if (cursor[index] < '0' || cursor[index] > '9') return false;
        year = year * 10 + (cursor[index] - '0');
    }
    cursor += 4;
    if (!consume(cursor, '-') || !parse_two_digits(cursor, month) ||
        !consume(cursor, '-') || !parse_two_digits(cursor, day) ||
        (*cursor != 'T' && *cursor != 't')) {
        return false;
    }
    ++cursor;
    if (!parse_two_digits(cursor, hour) || !consume(cursor, ':') ||
        !parse_two_digits(cursor, minute) || !consume(cursor, ':') ||
        !parse_two_digits(cursor, second)) {
        return false;
    }
    if (*cursor == '.') {
        ++cursor;
        const char* fraction_start = cursor;
        while (*cursor >= '0' && *cursor <= '9') ++cursor;
        if (cursor == fraction_start) return false;
    }
    if (*cursor == 'Z' || *cursor == 'z') {
        ++cursor;
    } else if (*cursor == '+' || *cursor == '-') {
        offset_sign = *cursor++;
        if (!parse_two_digits(cursor, offset_hour) || !consume(cursor, ':') ||
            !parse_two_digits(cursor, offset_minute)) {
            return false;
        }
    } else {
        return false;
    }
    if (*cursor != '\0' || year < 2020 || month < 1 || month > 12 || day < 1 ||
        day > 31 || hour < 0 || hour > 23 || minute < 0 || minute > 59 ||
        second < 0 || second > 60 ||
        offset_hour > 14 || offset_minute > 59) {
        return false;
    }

    const int64_t local_seconds =
        days_from_civil(year, static_cast<unsigned>(month), static_cast<unsigned>(day)) *
            86400LL +
        hour * 3600LL + minute * 60LL + second;
    const int64_t offset_seconds = offset_hour * 3600LL + offset_minute * 60LL;
    authoritative_epoch_utc_ =
        local_seconds - (offset_sign == '+' ? offset_seconds : -offset_seconds);
    authoritative_anchor_us_ = monotonic_us;
    authoritative_ = true;
    last_minute_key_ = -1;
    return true;
}

int LocalClock::shanghai_hour_at(int64_t monotonic_us) const
{
    int64_t local_seconds =
        (utc_seconds_at(monotonic_us) + kShanghaiUtcOffsetSeconds) % 86400LL;
    if (local_seconds < 0) local_seconds += 86400LL;
    return static_cast<int>(local_seconds / 3600LL);
}

bool LocalClock::elapsed_seconds_since(
    const char* iso8601,
    int64_t monotonic_us,
    std::uint32_t& output) const
{
    LocalClock started;
    if (!started.set_server_time(iso8601, 0)) return false;
    const int64_t elapsed = utc_seconds_at(monotonic_us) - started.utc_seconds_at(0);
    if (elapsed < 0 || elapsed > static_cast<int64_t>(UINT32_MAX)) return false;
    output = static_cast<std::uint32_t>(elapsed);
    return true;
}

bool LocalClock::refresh(
    int64_t monotonic_us,
    char* date_and_weekday,
    std::size_t date_size,
    char* time,
    std::size_t time_size)
{
    if (date_and_weekday == nullptr || date_size == 0U ||
        time == nullptr || time_size == 0U) {
        return false;
    }

    // The build value is UTC. Adding eight hours and formatting through
    // gmtime_r gives a timezone-independent Asia/Shanghai calendar value.
    const int64_t utc_seconds = utc_seconds_at(monotonic_us);
    const int64_t shanghai_seconds = utc_seconds + kShanghaiUtcOffsetSeconds;
    const int64_t minute_key = shanghai_seconds / 60LL;
    if (minute_key == last_minute_key_) {
        return false;
    }

    const std::time_t calendar_seconds =
        static_cast<std::time_t>(shanghai_seconds);
    std::tm calendar{};
    utc_calendar(calendar_seconds, calendar);

    std::snprintf(
        date_and_weekday,
        date_size,
        "%02d/%02d　%s",
        calendar.tm_mon + 1,
        calendar.tm_mday,
        kWeekdays[calendar.tm_wday]);
    std::snprintf(time, time_size, "%02d:%02d", calendar.tm_hour, calendar.tm_min);
    last_minute_key_ = minute_key;
    return true;
}

bool LocalClock::format_iso8601(
    int64_t monotonic_us,
    char* output,
    std::size_t output_size) const
{
    if (output == nullptr || output_size < 26U) return false;
    const std::time_t calendar_seconds = static_cast<std::time_t>(
        utc_seconds_at(monotonic_us) + kShanghaiUtcOffsetSeconds);
    std::tm calendar{};
    utc_calendar(calendar_seconds, calendar);
    return std::snprintf(
               output,
               output_size,
               "%04d-%02d-%02dT%02d:%02d:%02d+08:00",
               calendar.tm_year + 1900,
               calendar.tm_mon + 1,
               calendar.tm_mday,
               calendar.tm_hour,
               calendar.tm_min,
               calendar.tm_sec) < static_cast<int>(output_size);
}

const char* LocalClock::source_name() const
{
    if (authoritative_) return "BACKEND_SERVER_TIME+MONOTONIC";
    std::time_t system_utc = 0;
    return trusted_system_utc(system_utc)
        ? "SNTP_SYSTEM_TIME"
        : "BUILD_TIME_FALLBACK+MONOTONIC";
}

}  // namespace spark::app
