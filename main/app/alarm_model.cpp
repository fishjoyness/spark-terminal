#include "app/alarm_model.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>

namespace spark::app {

bool AlarmModel::valid(const AlarmEntry& entry)
{
    if (entry.hour > 23U || entry.minute > 59U || entry.label[0] == '\0') return false;
    if (entry.recurrence == AlarmRecurrence::kWeekly) {
        return entry.weekday_mask != 0U && (entry.weekday_mask & 0x80U) == 0U;
    }
    return entry.recurrence == AlarmRecurrence::kOnce ||
           entry.recurrence == AlarmRecurrence::kDaily;
}

bool AlarmModel::import_data(const AlarmPersistedData& data)
{
    if (data.version != 1U || data.count > kMaximumAlarms) return false;
    for (std::size_t index = 0; index < data.count; ++index) {
        if (!valid(data.entries[index])) return false;
    }
    data_ = data;
    data_.next_id = std::max<std::uint32_t>(1U, data_.next_id);
    return true;
}

AlarmPersistedData AlarmModel::export_data() const
{
    return data_;
}

bool AlarmModel::add(const AlarmEntry& requested)
{
    if (data_.count >= kMaximumAlarms || !valid(requested)) return false;
    AlarmEntry entry = requested;
    entry.id = data_.next_id++;
    entry.enabled = true;
    entry.once_date[sizeof(entry.once_date) - 1U] = '\0';
    entry.label[sizeof(entry.label) - 1U] = '\0';
    data_.entries[data_.count++] = entry;
    return true;
}

bool AlarmModel::update(std::size_t index, const AlarmEntry& requested)
{
    if (index >= data_.count || !valid(requested)) return false;
    AlarmEntry entry = requested;
    entry.id = data_.entries[index].id;
    entry.once_date[sizeof(entry.once_date) - 1U] = '\0';
    entry.label[sizeof(entry.label) - 1U] = '\0';
    data_.entries[index] = entry;
    return true;
}

bool AlarmModel::remove(std::size_t index)
{
    if (index >= data_.count) return false;
    for (std::size_t next = index + 1U; next < data_.count; ++next) {
        data_.entries[next - 1U] = data_.entries[next];
    }
    data_.entries[--data_.count] = {};
    return true;
}

bool AlarmModel::find_index_by_id(std::uint32_t id, std::size_t& index) const
{
    if (id == 0U) return false;
    for (std::size_t candidate = 0U; candidate < data_.count; ++candidate) {
        if (data_.entries[candidate].id != id) continue;
        index = candidate;
        return true;
    }
    return false;
}

bool AlarmModel::remove_by_id(std::uint32_t id)
{
    std::size_t index = 0U;
    return find_index_by_id(id, index) && remove(index);
}

std::size_t AlarmModel::remove_all()
{
    const std::size_t removed = data_.count;
    data_.count = 0U;
    for (AlarmEntry& entry : data_.entries) entry = {};
    return removed;
}

bool AlarmModel::set_enabled(std::size_t index, bool enabled)
{
    if (index >= data_.count || data_.entries[index].enabled == enabled) return false;
    data_.entries[index].enabled = enabled;
    return true;
}

namespace {

constexpr std::uint16_t kMinutesPerDay = 24U * 60U;

std::uint16_t day_of_year(std::uint8_t month, std::uint8_t day)
{
    constexpr std::uint16_t starts[] = {
        0U, 0U, 31U, 60U, 91U, 121U, 152U,
        182U, 213U, 244U, 274U, 305U, 335U,
    };
    if (month < 1U || month > 12U || day < 1U || day > 31U) return 0U;
    return static_cast<std::uint16_t>(starts[month] + day - 1U);
}

bool once_month_day(const AlarmEntry& entry, std::uint8_t& month, std::uint8_t& day)
{
    unsigned parsed_month = 0U;
    unsigned parsed_day = 0U;
    const char* value = entry.once_date;
    const bool parsed = std::strlen(value) == 10U
        ? std::sscanf(value + 5U, "%2u-%2u", &parsed_month, &parsed_day) == 2
        : std::sscanf(value, "%2u/%2u", &parsed_month, &parsed_day) == 2;
    if (!parsed || parsed_month < 1U || parsed_month > 12U ||
        parsed_day < 1U || parsed_day > 31U) return false;
    month = static_cast<std::uint8_t>(parsed_month);
    day = static_cast<std::uint8_t>(parsed_day);
    return true;
}

std::uint8_t occurrence_day_offset(const AlarmEntry& entry, const AlarmNow& now)
{
    const std::uint16_t current_minutes =
        static_cast<std::uint16_t>(now.hour * 60U + now.minute);
    const std::uint16_t alarm_minutes =
        static_cast<std::uint16_t>(entry.hour * 60U + entry.minute);
    switch (entry.recurrence) {
        case AlarmRecurrence::kDaily:
            return alarm_minutes >= current_minutes ? 0U : 1U;
        case AlarmRecurrence::kWeekly:
            for (std::uint8_t offset = 0U; offset <= 7U; ++offset) {
                const std::uint8_t weekday = static_cast<std::uint8_t>(
                    (now.weekday + offset) % 7U);
                if ((entry.weekday_mask & (1U << weekday)) == 0U) continue;
                if (offset != 0U || alarm_minutes >= current_minutes) return offset;
            }
            return 7U;
        case AlarmRecurrence::kOnce: {
            std::uint8_t month = 0U;
            std::uint8_t day = 0U;
            if (!once_month_day(entry, month, day)) {
                return alarm_minutes >= current_minutes ? 0U : 1U;
            }
            const std::uint16_t current_day = day_of_year(now.month, now.day);
            const std::uint16_t target_day = day_of_year(month, day);
            std::uint16_t offset = target_day >= current_day
                ? target_day - current_day
                : static_cast<std::uint16_t>(366U - current_day + target_day);
            if (offset == 0U && alarm_minutes < current_minutes) offset = 366U;
            return static_cast<std::uint8_t>(std::min<std::uint16_t>(offset, 255U));
        }
    }
    return 0U;
}

std::uint32_t occurrence_minutes(const AlarmEntry& entry, const AlarmNow& now)
{
    const std::uint8_t offset = occurrence_day_offset(entry, now);
    const std::uint16_t current_minutes =
        static_cast<std::uint16_t>(now.hour * 60U + now.minute);
    const std::uint16_t alarm_minutes =
        static_cast<std::uint16_t>(entry.hour * 60U + entry.minute);
    return static_cast<std::uint32_t>(offset) * kMinutesPerDay +
        alarm_minutes - (offset == 0U ? current_minutes : 0U);
}

}  // namespace

bool AlarmModel::next_enabled(const AlarmNow& now, AlarmOccurrence& output) const
{
    if (!now.valid) return false;
    bool found = false;
    std::uint32_t best = std::numeric_limits<std::uint32_t>::max();
    for (std::size_t index = 0U; index < data_.count; ++index) {
        const AlarmEntry& entry = data_.entries[index];
        if (!entry.enabled) continue;
        const std::uint32_t minutes = occurrence_minutes(entry, now);
        if (found && minutes >= best) continue;
        found = true;
        best = minutes;
        output.index = index;
        output.minutes_until = static_cast<std::uint16_t>(
            std::min<std::uint32_t>(minutes, UINT16_MAX));
        output.day_offset = occurrence_day_offset(entry, now);
    }
    return found;
}

std::size_t AlarmModel::sorted_indices(
    const AlarmNow& now,
    std::array<std::size_t, kMaximumAlarms>& output) const
{
    for (std::size_t index = 0U; index < data_.count; ++index) output[index] = index;
    std::stable_sort(output.begin(), output.begin() + data_.count,
        [this, &now](std::size_t left, std::size_t right) {
            const AlarmEntry& lhs = data_.entries[left];
            const AlarmEntry& rhs = data_.entries[right];
            if (lhs.enabled != rhs.enabled) return lhs.enabled;
            if (lhs.enabled && now.valid) {
                const std::uint32_t lhs_minutes = occurrence_minutes(lhs, now);
                const std::uint32_t rhs_minutes = occurrence_minutes(rhs, now);
                if (lhs_minutes != rhs_minutes) return lhs_minutes < rhs_minutes;
            }
            const unsigned lhs_clock = lhs.hour * 60U + lhs.minute;
            const unsigned rhs_clock = rhs.hour * 60U + rhs.minute;
            return lhs_clock != rhs_clock ? lhs_clock < rhs_clock : lhs.id < rhs.id;
        });
    return data_.count;
}

bool AlarmModel::due(
    const char* yyyy_mm_dd,
    std::uint8_t weekday_index,
    std::uint8_t hour,
    std::uint8_t minute,
    std::uint32_t minute_key,
    std::size_t* due_index)
{
    if (due_index == nullptr || minute_key == last_fired_minute_key_ ||
        weekday_index > 6U || yyyy_mm_dd == nullptr) return false;
    for (std::size_t index = 0U; index < data_.count; ++index) {
        const AlarmEntry& entry = data_.entries[index];
        if (!entry.enabled || entry.hour != hour || entry.minute != minute) continue;
        bool matches = false;
        switch (entry.recurrence) {
            case AlarmRecurrence::kOnce:
                matches = entry.once_date[0] == '\0' ||
                    std::strcmp(entry.once_date, yyyy_mm_dd) == 0 ||
                    (std::strlen(entry.once_date) == 10U &&
                     std::strlen(yyyy_mm_dd) == 5U &&
                     entry.once_date[5] == yyyy_mm_dd[0] &&
                     entry.once_date[6] == yyyy_mm_dd[1] &&
                     entry.once_date[8] == yyyy_mm_dd[3] &&
                     entry.once_date[9] == yyyy_mm_dd[4]);
                break;
            case AlarmRecurrence::kDaily:
                matches = true;
                break;
            case AlarmRecurrence::kWeekly:
                matches = (entry.weekday_mask & (1U << weekday_index)) != 0U;
                break;
        }
        if (matches) {
            *due_index = index;
            return true;
        }
    }
    return false;
}

void AlarmModel::mark_fired(std::size_t index, std::uint32_t minute_key)
{
    if (index >= data_.count) return;
    last_fired_minute_key_ = minute_key;
    // Keep the entry intact while it is ringing. A completed ONE_SHOT is
    // removed only when the user (or a future automatic stop path) dismisses
    // the ring, so the UI and audio path retain the exact alarm identity.
}

std::size_t AlarmModel::cleanup_expired_once(
    const char* yyyy_mm_dd,
    std::uint8_t hour,
    std::uint8_t minute)
{
    if (yyyy_mm_dd == nullptr || std::strlen(yyyy_mm_dd) != 10U ||
        hour > 23U || minute > 59U) return 0U;
    const unsigned now_clock = static_cast<unsigned>(hour) * 60U + minute;
    std::size_t removed = 0U;
    std::size_t index = 0U;
    while (index < data_.count) {
        const AlarmEntry& entry = data_.entries[index];
        if (entry.recurrence != AlarmRecurrence::kOnce ||
            std::strlen(entry.once_date) != 10U) {
            ++index;
            continue;
        }
        const int date_order = std::strcmp(entry.once_date, yyyy_mm_dd);
        const unsigned alarm_clock =
            static_cast<unsigned>(entry.hour) * 60U + entry.minute;
        // Equal minute is still eligible to ring. Only a strictly older
        // target is expired.
        if (date_order > 0 || (date_order == 0 && alarm_clock >= now_clock)) {
            ++index;
            continue;
        }
        remove(index);
        ++removed;
    }
    return removed;
}

std::size_t AlarmModel::count() const
{
    return data_.count;
}

const AlarmEntry& AlarmModel::at(std::size_t index) const
{
    return data_.entries[index < data_.count ? index : 0U];
}

const char* alarm_recurrence_name(AlarmRecurrence recurrence)
{
    switch (recurrence) {
        case AlarmRecurrence::kOnce: return "仅一次";
        case AlarmRecurrence::kDaily: return "每天";
        case AlarmRecurrence::kWeekly: return "每周";
    }
    return "仅一次";
}

const char* alarm_repeat_summary(const AlarmEntry& entry)
{
    if (entry.recurrence == AlarmRecurrence::kWeekly && entry.weekday_mask == 0x1FU) {
        return "工作日";
    }
    return alarm_recurrence_name(entry.recurrence);
}

}  // namespace spark::app
