#include "app/local_fixture.h"

#include <cstdio>
#include <cstring>

namespace spark::app {

LocalFixtureProvider::LocalFixtureProvider()
{
    snapshot_.source = SnapshotSource::kLocalFixture;
    std::strcpy(snapshot_.current_plan_time_range, "14:00 - 16:00");
    std::strcpy(snapshot_.current_plan_title, "写数学");
    std::strcpy(snapshot_.next_plan_time_range, "16:00 - 18:00");
    std::strcpy(snapshot_.next_plan_title, "英语阅读");
    std::strcpy(snapshot_.schedule[0].time, "16:00");
    std::strcpy(snapshot_.schedule[0].title, "英语阅读");
    std::strcpy(snapshot_.schedule[1].time, "18:00");
    std::strcpy(snapshot_.schedule[1].title, "错题复盘");
    snapshot_.schedule_count = 2U;
    snapshot_.schedule_current_index = 0U;
    std::strcpy(snapshot_.schedule_range, "1-2 / 4");
    snapshot_.completed_focus_seconds = 2U * 60U * 60U + 6U * 60U;
    snapshot_.completed_count = 4U;
    snapshot_.streak_days = 7U;
    snapshot_.streak_days_known = true;
    snapshot_.statistics_known = true;
    snapshot_.weekly_completed_focus_seconds = 8U * 60U * 60U;
    snapshot_.weekly_completed_count = 12U;
    snapshot_.weekly_elapsed_natural_days = 4U;
    snapshot_.weekly_stats_available = true;
    snapshot_.transport_online = true;
    refresh_clock(0);
}

void LocalFixtureProvider::copy_snapshot(TerminalSnapshot& output) const
{
    output = snapshot_;
}

bool LocalFixtureProvider::refresh_clock(int64_t monotonic_us)
{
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
    return changed;
}

std::int64_t LocalFixtureProvider::utc_seconds_at(std::int64_t monotonic_us) const
{
    return clock_.utc_seconds_at(monotonic_us);
}

const char* LocalFixtureProvider::clock_source_name() const
{
    return clock_.source_name();
}

bool LocalFixtureProvider::consume_data_change()
{
    return false;
}

bool LocalFixtureProvider::sync_in_progress() const
{
    return false;
}

const char* LocalFixtureProvider::source_name() const
{
    return "LOCAL/FIXTURE";
}

bool LocalFixtureProvider::focus_commands_enabled() const
{
    return true;
}

const char* LocalFixtureProvider::focus_write_mode_name() const
{
    return "LOCAL_RAM_ONLY";
}

bool LocalFixtureProvider::begin_focus(const char*, const char*, int64_t)
{
    return true;
}

bool LocalFixtureProvider::finish_focus(uint32_t duration_seconds, int64_t)
{
    snapshot_.completed_focus_seconds += duration_seconds;
    ++snapshot_.completed_count;
    snapshot_.weekly_completed_focus_seconds += duration_seconds;
    ++snapshot_.weekly_completed_count;
    return true;
}

void LocalFixtureProvider::request_sync(SyncTrigger)
{
}

void LocalFixtureProvider::set_online(bool online)
{
    snapshot_.transport_online = online;
}

}  // namespace spark::app
