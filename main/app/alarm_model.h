#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace spark::app {

inline constexpr std::size_t kMaximumAlarms = 6U;

enum class AlarmRecurrence : std::uint8_t {
    kOnce = 0,
    kDaily = 1,
    kWeekly = 2,
};

struct AlarmEntry {
    std::uint32_t id = 0U;
    std::uint8_t hour = 7U;
    std::uint8_t minute = 0U;
    AlarmRecurrence recurrence = AlarmRecurrence::kOnce;
    std::uint8_t weekday_mask = 0U;
    bool enabled = true;
    char once_date[11]{};
    char label[49]{};
};

struct AlarmPersistedData {
    std::uint32_t version = 1U;
    std::uint32_t next_id = 1U;
    std::uint8_t count = 0U;
    std::array<AlarmEntry, kMaximumAlarms> entries{};
};

struct AlarmNow {
    std::uint8_t month = 1U;
    std::uint8_t day = 1U;
    std::uint8_t weekday = 0U;  // Monday = 0 ... Sunday = 6.
    std::uint8_t hour = 0U;
    std::uint8_t minute = 0U;
    bool valid = false;
    std::uint16_t year = 0U;
};

struct AlarmOccurrence {
    std::size_t index = 0U;
    std::uint16_t minutes_until = 0U;
    std::uint8_t day_offset = 0U;
};

class AlarmModel {
public:
    bool import_data(const AlarmPersistedData& data);
    AlarmPersistedData export_data() const;

    bool add(const AlarmEntry& requested);
    bool update(std::size_t index, const AlarmEntry& requested);
    bool remove(std::size_t index);
    bool remove_by_id(std::uint32_t id);
    std::size_t remove_all();
    bool find_index_by_id(std::uint32_t id, std::size_t& index) const;
    bool set_enabled(std::size_t index, bool enabled);
    bool next_enabled(const AlarmNow& now, AlarmOccurrence& output) const;
    std::size_t sorted_indices(
        const AlarmNow& now,
        std::array<std::size_t, kMaximumAlarms>& output) const;
    bool due(
        const char* yyyy_mm_dd,
        std::uint8_t weekday_index,
        std::uint8_t hour,
        std::uint8_t minute,
        std::uint32_t minute_key,
        std::size_t* due_index);
    void mark_fired(std::size_t index, std::uint32_t minute_key);
    std::size_t cleanup_expired_once(
        const char* yyyy_mm_dd,
        std::uint8_t hour,
        std::uint8_t minute);

    std::size_t count() const;
    const AlarmEntry& at(std::size_t index) const;

private:
    static bool valid(const AlarmEntry& entry);

    AlarmPersistedData data_{};
    std::uint32_t last_fired_minute_key_ = 0U;
};

const char* alarm_recurrence_name(AlarmRecurrence recurrence);
const char* alarm_repeat_summary(const AlarmEntry& entry);

}  // namespace spark::app
