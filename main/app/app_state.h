#pragma once

#include <cstddef>
#include <cstdint>

#include "data/activity_catalog.h"
#include "audio/voice_volume.h"
#include "app/timer_model.h"
#include "app/brightness.h"
#include "app/alarm_model.h"

namespace spark::app {

enum class AppScreen : uint8_t {
    kSplash,
    kHome,
    kVoiceHome,
    kSubjectMenu,
    kActivityMenu,
    kReadyToStart,
    kRunning,
    kCompleteConfirm,
    kCompleteFeedback,
    kFocusRecovery,
    kSchedule,
    kScheduleDay,
    kAchievements,
    kWeeklySummary,
    kTimer,
    kTimerSet,
    kTimerDetail,
    kTimerCancelConfirm,
    kTimerAlarm,
    kAlarm,
    kAlarmList,
    kAlarmCreate,
    kAlarmEdit,
    kAlarmDeleteConfirm,
    kAlarmRinging,
    kSystemStatus,
    kVolumeSetting,
    kBrightnessSetting,
    kWifiSettings,
    kDeviceInfo,
    kListening,
    kVoiceSending,
    kVoiceResult,
    kVoiceSpeaking,
    kVoiceError,
    kVoiceOverlay,
};

enum class AppAction : uint8_t {
    kNone,
    kStart,
    kComplete,
    kVoiceStart,
    kVoiceSubmit,
    kVoiceCancel,
    kVoicePlaybackCancel,
    kVolumePreview,
    kVolumeSave,
    kVolumeRestore,
    kBrightnessPreview,
    kBrightnessSave,
    kBrightnessRestore,
    kWifiActivate,
    kTimerStart,
    kTimerPause,
    kTimerResume,
    kTimerCancel,
    kTimerAlarmStart,
    kTimerAlarmStop,
    kAlarmCreated,
    kAlarmSave,
    kAlarmDelete,
    kAlarmRingStart,
    kAlarmRingStop,
    kAlarmCleanup,
};

struct AppUpdate {
    bool visual_changed = false;
    AppAction action = AppAction::kNone;
};

struct CompletedFocus {
    const data::ActivityDefinition* activity = nullptr;
    uint32_t duration_seconds = 0;
    bool completed = false;
};

class AppState {
public:
    void show_home();
    void show_home_root();
    void show_voice_home();
    void show_alarm_root();
    void show_timer_root();
    AppUpdate show_focus_selection();

    AppUpdate on_ec11_rotation(int detents, int64_t now_us);
    AppUpdate on_ec11_click(int64_t now_us);
    AppUpdate on_ec11_long_press(int64_t now_us);
    AppUpdate on_green_short(int64_t now_us);
    AppUpdate on_red_short(int64_t now_us);
    AppUpdate on_tick(int64_t now_us);
    AppUpdate dismiss_feedback();
    AppUpdate show_voice_sending();
    AppUpdate show_voice_result(
        int64_t now_us,
        std::size_t line_count,
        std::size_t visible_line_count);
    AppUpdate show_voice_speaking();
    AppUpdate show_voice_error(int64_t now_us);
    AppUpdate show_voice_quota_exhausted();
    bool voice_quota_exhausted() const;
    AppUpdate cancel_voice();
    AppUpdate cancel_voice_sending();
    AppUpdate cancel_voice_playback();
    void configure_schedule(std::size_t item_count, std::size_t current_index);
    void configure_schedule_day_scroll(
        std::size_t maximum_scroll_px,
        std::size_t initial_scroll_px,
        std::size_t step_px);
    void configure_voice_volume(std::uint8_t percent);
    void configure_brightness(std::uint8_t percent);
    void configure_wifi_entry_count(std::size_t count);
    void configure_timer_last_minutes(std::uint16_t minutes);
    void show_focus_recovery();
    bool restore_active_focus(
        const char* activity_code,
        std::uint32_t elapsed_seconds,
        std::int64_t now_us);
    bool clear_active_focus_from_backend();
    AppUpdate start_timer_from_voice(std::uint16_t minutes, std::int64_t now_us);
    bool restore_timer_running_from_sleep(
        std::uint16_t duration_minutes,
        std::uint32_t remaining_seconds,
        std::int64_t now_us);
    bool restore_timer_paused_from_sleep(
        std::uint16_t duration_minutes,
        std::uint32_t remaining_seconds);
    bool restore_timer_ringing_from_sleep(std::uint16_t duration_minutes);
    AppUpdate start_focus_from_voice(
        const char* subject_code,
        const char* activity_code,
        std::int64_t now_us);
    AppUpdate stop_focus_from_voice(std::int64_t now_us);
    void rollback_focus_start_from_voice();
    void rollback_focus_start();
    void rollback_focus_completion(std::int64_t now_us);
    AppUpdate add_alarm_from_voice(
        std::uint8_t hour,
        std::uint8_t minute,
        AlarmRecurrence recurrence,
        const char* date,
        std::uint8_t weekday_mask,
        const char* label);
    AppUpdate remove_alarm_from_voice(
        std::uint8_t hour,
        std::uint8_t minute,
        AlarmRecurrence recurrence,
        const char* date,
        std::uint8_t weekday_mask,
        std::uint32_t& removed_id,
        std::size_t& match_count);
    AppUpdate check_alarm_due(
        const char* yyyy_mm_dd,
        std::uint8_t weekday_index,
        std::uint8_t hour,
        std::uint8_t minute,
        std::uint32_t minute_key);
    AppUpdate cleanup_expired_alarms(
        const char* yyyy_mm_dd,
        std::uint8_t hour,
        std::uint8_t minute);
    void configure_alarms(const AlarmPersistedData& data);
    std::size_t remove_all_alarms();
    void configure_alarm_now(const AlarmNow& now);

    AppScreen screen() const;
    bool running() const;
    std::size_t subject_index() const;
    std::size_t activity_index() const;
    std::size_t schedule_scroll_px() const;
    std::size_t voice_response_top_line() const;
    std::size_t voice_response_line_count() const;
    std::size_t voice_response_max_scroll() const;
    std::uint8_t voice_volume_percent() const;
    std::uint8_t original_voice_volume_percent() const;
    std::uint8_t brightness_percent() const;
    std::uint8_t original_brightness_percent() const;
    std::size_t system_settings_index() const;
    std::size_t wifi_entry_index() const;
    std::uint16_t timer_last_minutes() const;
    std::uint16_t timer_selected_minutes() const;
    std::uint16_t timer_duration_minutes() const;
    std::int64_t timer_end_us() const;
    std::int64_t timer_paused_remaining_us() const;
    std::uint32_t timer_remaining_seconds(std::int64_t now_us) const;
    bool timer_running() const;
    bool timer_paused() const;
    bool timer_active() const;
    bool timer_alarm_active() const;
    AppScreen timer_interrupted_screen() const;
    bool voice_response_auto_follow() const;
    void update_voice_response_layout(
        std::size_t line_count,
        std::size_t visible_line_count);
    const data::SubjectDefinition& selected_subject() const;
    const data::ActivityDefinition& selected_activity() const;
    uint32_t elapsed_seconds(int64_t now_us) const;
    uint32_t feedback_elapsed_ms(int64_t now_us) const;
    const CompletedFocus& last_completed() const;
    const AlarmModel& alarms() const;
    const AlarmEntry& alarm_draft() const;
    const AlarmNow& alarm_now() const;
    std::size_t alarm_list_selected_index() const;
    std::size_t alarm_selected_model_index() const;
    std::uint8_t alarm_editor_field() const;
    std::uint8_t alarm_editor_value_field() const;
    std::size_t ringing_alarm_index() const;
    AppScreen alarm_interrupted_screen() const;

private:
    static void rotate_index(std::size_t& index, std::size_t count, int detents);
    AppScreen browse_screen() const;
    AppUpdate set_screen(AppScreen screen);
    AppUpdate start_selected_focus(int64_t now_us);
    AppUpdate complete_running_focus(int64_t now_us);
    AppUpdate dismiss_alarm_ring();
    AppUpdate begin_alarm_create();
    AppUpdate begin_alarm_edit();
    void select_alarm_model_index(std::size_t model_index);
    void rotate_alarm_repeat(int detents);

    AppScreen screen_ = AppScreen::kSplash;
    std::size_t browse_index_ = 0;
    std::size_t subject_index_ = 0;
    std::size_t activity_index_ = 0;
    std::size_t schedule_count_ = 0;
    std::size_t schedule_current_index_ = 0;
    std::size_t schedule_scroll_px_ = 0;
    std::size_t schedule_max_scroll_px_ = 0;
    std::size_t schedule_scroll_step_px_ = 1;
    bool schedule_scroll_initialized_ = false;
    std::size_t voice_response_top_line_ = 0U;
    std::size_t voice_response_line_count_ = 0U;
    std::size_t voice_response_max_scroll_ = 0U;
    bool voice_response_auto_follow_ = true;
    audio::VoiceVolumeEditor voice_volume_editor_{};
    BrightnessEditor brightness_editor_{};
    std::size_t system_settings_index_ = 0U;
    std::size_t wifi_entry_index_ = 0U;
    std::size_t wifi_entry_count_ = 1U;
    TimerModel timer_{};
    AlarmModel alarms_{};
    AlarmNow alarm_now_{};
    AlarmEntry alarm_draft_{};
    std::size_t alarm_list_selected_index_ = 0U;
    std::size_t alarm_edit_model_index_ = 0U;
    std::uint8_t alarm_editor_field_ = 0U;
    std::uint8_t alarm_editor_value_field_ = UINT8_MAX;
    std::size_t ringing_alarm_index_ = 0U;
    std::uint32_t ringing_alarm_id_ = 0U;
    AppScreen alarm_interrupted_screen_ = AppScreen::kAlarm;
    AppScreen timer_interrupted_screen_ = AppScreen::kTimer;
    AppScreen system_return_screen_ = AppScreen::kHome;
    bool running_ = false;
    bool voice_quota_exhausted_ = false;
    int64_t focus_start_us_ = 0;
    int64_t feedback_start_us_ = 0;
    int64_t voice_message_start_us_ = 0;
    CompletedFocus last_completed_{};
};

const char* app_screen_name(AppScreen screen);

}  // namespace spark::app
