#pragma once

#include <cstddef>
#include <cstdint>

namespace spark::ui {

struct HeaderModel {
    const char* date_and_weekday;
    const char* time;
    const char* battery_text = nullptr;
    bool battery_low = false;
};

struct PlanModel {
    const char* time_range;
    const char* title;
};

enum class SubjectColor : uint8_t {
    kMath,
    kEnglish,
    kCs408,
    kProject,
    kPolitics,
};

constexpr SubjectColor subject_color_for_order(std::size_t index)
{
    switch (index % 5U) {
        case 0U: return SubjectColor::kMath;
        case 1U: return SubjectColor::kEnglish;
        case 2U: return SubjectColor::kCs408;
        case 3U: return SubjectColor::kProject;
        default: return SubjectColor::kPolitics;
    }
}

struct FocusModel {
    PlanModel plan;
    const char* activity;
    const char* elapsed;
    SubjectColor color;
};

struct ScheduleItem {
    const char* time;
    const char* title;
};

struct AchievementModel {
    const char* total_duration;
    const char* completed_count;
    const char* streak_days;
};

struct WeeklySummaryModel {
    bool available = false;
    std::uint32_t total_focus_seconds = 0U;
    std::uint32_t completion_count = 0U;
    std::uint8_t elapsed_natural_days = 0U;
};

struct MenuItem {
    const char* label;
    SubjectColor color;
};

struct MenuModel {
    const char* title;
    const MenuItem* items;
    std::size_t item_count;
    std::size_t selected_index;
};

enum class VoiceState : uint8_t {
    kListening,
    kRecorded,
    kCaptureError,
    kProcessing,
    kResult,
    kSpeaking,
    kLocalOnly,
    kError,
    kFreeQuotaExhausted,
};

struct VoicePageModel {
    VoiceState state;
    const char* response_text;
    std::size_t visible_codepoints;
    uint32_t animation_ms;
    const char* metric_text = nullptr;
    const char* detail_text = nullptr;
    const char* footer_text = nullptr;
    std::uint8_t audio_level = 0U;
    std::size_t response_top_line = 0U;
    HeaderModel header{nullptr, nullptr};
};

struct DemoModel {
    HeaderModel header;
    HeaderModel completed_header;
    PlanModel current_plan;
    PlanModel next_plan;
    FocusModel focus;
    ScheduleItem schedule[2];
    const char* schedule_range;
    AchievementModel achievement;
    const char* data_status = nullptr;
};

}  // namespace spark::ui
