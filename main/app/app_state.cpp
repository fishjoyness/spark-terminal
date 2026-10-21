#include "app/app_state.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <cstdio>

namespace spark::app {
namespace {

constexpr int64_t kCompletionFeedbackUs = 1800LL * 1000LL;
constexpr int64_t kVoiceErrorUs = 2000LL * 1000LL;
constexpr std::array<AppScreen, 6> kRootScreens{
    AppScreen::kHome,
    AppScreen::kSchedule,
    AppScreen::kAchievements,
    AppScreen::kTimer,
    AppScreen::kAlarm,
    AppScreen::kVoiceHome,
};

constexpr std::size_t root_index_of(AppScreen screen)
{
    for (std::size_t index = 0U; index < kRootScreens.size(); ++index) {
        if (kRootScreens[index] == screen) return index;
    }
    return 0U;
}

std::uint8_t days_in_month(std::uint16_t year, std::uint8_t month)
{
    constexpr std::uint8_t days[] = {
        0U, 31U, 28U, 31U, 30U, 31U, 30U,
        31U, 31U, 30U, 31U, 30U, 31U,
    };
    if (month < 1U || month > 12U) return 0U;
    if (month != 2U) return days[month];
    const bool leap = (year % 4U == 0U && year % 100U != 0U) || year % 400U == 0U;
    return leap ? 29U : 28U;
}

void assign_manual_once_date(AlarmEntry& entry, const AlarmNow& now)
{
    if (entry.recurrence != AlarmRecurrence::kOnce ||
        entry.once_date[0] != '\0' || !now.valid || now.year < 2000U) return;
    std::uint16_t year = now.year;
    std::uint8_t month = now.month;
    std::uint8_t day = now.day;
    const unsigned selected_clock =
        static_cast<unsigned>(entry.hour) * 60U + entry.minute;
    const unsigned current_clock =
        static_cast<unsigned>(now.hour) * 60U + now.minute;
    if (selected_clock < current_clock) {
        ++day;
        if (day > days_in_month(year, month)) {
            day = 1U;
            ++month;
            if (month > 12U) {
                month = 1U;
                ++year;
            }
        }
    }
    std::snprintf(entry.once_date, sizeof(entry.once_date),
                  "%04u-%02u-%02u",
                  static_cast<unsigned>(year % 10000U),
                  static_cast<unsigned>(month % 100U),
                  static_cast<unsigned>(day % 100U));
}

}  // namespace

void AppState::rotate_index(std::size_t& index, std::size_t count, int detents)
{
    if (count == 0U) {
        return;
    }
    while (detents > 0) {
        index = (index + 1U) % count;
        --detents;
    }
    while (detents < 0) {
        index = index == 0U ? count - 1U : index - 1U;
        ++detents;
    }
}

void AppState::show_home()
{
    screen_ = running_ ? AppScreen::kRunning : AppScreen::kHome;
    browse_index_ = root_index_of(AppScreen::kHome);
}

void AppState::show_home_root()
{
    screen_ = AppScreen::kHome;
    browse_index_ = root_index_of(AppScreen::kHome);
}

void AppState::show_voice_home()
{
    screen_ = AppScreen::kVoiceHome;
    browse_index_ = root_index_of(AppScreen::kVoiceHome);
}

void AppState::show_alarm_root()
{
    screen_ = AppScreen::kAlarm;
    browse_index_ = root_index_of(AppScreen::kAlarm);
}

void AppState::show_timer_root()
{
    screen_ = AppScreen::kTimer;
    browse_index_ = root_index_of(AppScreen::kTimer);
}

AppUpdate AppState::show_focus_selection()
{
    subject_index_ = 0U;
    activity_index_ = 0U;
    return set_screen(AppScreen::kSubjectMenu);
}

AppScreen AppState::browse_screen() const
{
    return kRootScreens[browse_index_ % kRootScreens.size()];
}

AppUpdate AppState::set_screen(AppScreen screen)
{
    if (screen_ == screen) {
        return {};
    }
    screen_ = screen;
    return {true, AppAction::kNone};
}

void AppState::rotate_alarm_repeat(int detents)
{
    int repeat = alarm_draft_.recurrence == AlarmRecurrence::kOnce ? 0 :
        (alarm_draft_.recurrence == AlarmRecurrence::kDaily ? 1 : 2);
    repeat = (repeat + detents % 3 + 3) % 3;
    if (repeat == 0) {
        alarm_draft_.recurrence = AlarmRecurrence::kOnce;
        alarm_draft_.weekday_mask = 0U;
    } else if (repeat == 1) {
        alarm_draft_.recurrence = AlarmRecurrence::kDaily;
        alarm_draft_.weekday_mask = 0U;
    } else {
        alarm_draft_.recurrence = AlarmRecurrence::kWeekly;
        alarm_draft_.weekday_mask = 0x1FU;
    }
}

AppUpdate AppState::begin_alarm_create()
{
    alarm_draft_ = {};
    alarm_draft_.hour = alarm_now_.valid ? alarm_now_.hour : 7U;
    alarm_draft_.minute = alarm_now_.valid ? alarm_now_.minute : 0U;
    alarm_draft_.recurrence = AlarmRecurrence::kOnce;
    alarm_draft_.enabled = true;
    std::snprintf(alarm_draft_.label, sizeof(alarm_draft_.label), "闹钟");
    alarm_editor_field_ = 0U;
    alarm_editor_value_field_ = UINT8_MAX;
    return set_screen(AppScreen::kAlarmCreate);
}

AppUpdate AppState::begin_alarm_edit()
{
    if (alarms_.count() == 0U) return {};
    alarm_edit_model_index_ = alarm_selected_model_index();
    alarm_draft_ = alarms_.at(alarm_edit_model_index_);
    alarm_editor_field_ = 0U;
    alarm_editor_value_field_ = UINT8_MAX;
    return set_screen(AppScreen::kAlarmEdit);
}

void AppState::select_alarm_model_index(std::size_t model_index)
{
    std::array<std::size_t, kMaximumAlarms> order{};
    const std::size_t count = alarms_.sorted_indices(alarm_now_, order);
    for (std::size_t index = 0U; index < count; ++index) {
        if (order[index] == model_index) {
            alarm_list_selected_index_ = index;
            return;
        }
    }
    alarm_list_selected_index_ = count == 0U ? 0U : std::min(alarm_list_selected_index_, count - 1U);
}

AppUpdate AppState::start_selected_focus(int64_t now_us)
{
    if (screen_ != AppScreen::kReadyToStart || running_) return {};
    running_ = true;
    focus_start_us_ = now_us;
    browse_index_ = root_index_of(AppScreen::kHome);
    last_completed_ = {};
    screen_ = AppScreen::kRunning;
    return {true, AppAction::kStart};
}

AppUpdate AppState::complete_running_focus(int64_t now_us)
{
    if (screen_ != AppScreen::kCompleteConfirm || !running_) return {};
    last_completed_.activity = &selected_activity();
    last_completed_.duration_seconds = elapsed_seconds(now_us);
    last_completed_.completed = true;
    running_ = false;
    feedback_start_us_ = now_us;
    browse_index_ = root_index_of(AppScreen::kHome);
    screen_ = AppScreen::kCompleteFeedback;
    return {true, AppAction::kComplete};
}

AppUpdate AppState::on_ec11_rotation(int detents, int64_t)
{
    if (detents == 0) {
        return {};
    }

    switch (screen_) {
        case AppScreen::kScheduleDay: {
            const std::size_t previous = schedule_scroll_px_;
            while (detents > 0 && schedule_scroll_px_ < schedule_max_scroll_px_) {
                schedule_scroll_px_ = std::min(
                    schedule_max_scroll_px_,
                    schedule_scroll_px_ + schedule_scroll_step_px_);
                --detents;
            }
            while (detents < 0 && schedule_scroll_px_ > 0U) {
                schedule_scroll_px_ = schedule_scroll_px_ > schedule_scroll_step_px_
                    ? schedule_scroll_px_ - schedule_scroll_step_px_
                    : 0U;
                ++detents;
            }
            return {previous != schedule_scroll_px_, AppAction::kNone};
        }

        case AppScreen::kVoiceSpeaking:
        case AppScreen::kVoiceResult: {
            const std::size_t previous = voice_response_top_line_;
            while (detents > 0 &&
                   voice_response_top_line_ < voice_response_max_scroll_) {
                ++voice_response_top_line_;
                --detents;
            }
            while (detents < 0 && voice_response_top_line_ > 0U) {
                --voice_response_top_line_;
                ++detents;
            }
            if (screen_ == AppScreen::kVoiceSpeaking) {
                voice_response_auto_follow_ =
                    voice_response_top_line_ == voice_response_max_scroll_;
            }
            const bool changed = previous != voice_response_top_line_;
            // Keep VOICE_RESULT on the established visual_changed ->
            // render_full() path. A dedicated partial-present path regressed on
            // real ST7789 hardware even though its state-only host tests passed.
            return {changed, AppAction::kNone};
        }

        case AppScreen::kHome:
        case AppScreen::kVoiceHome:
        case AppScreen::kSchedule:
        case AppScreen::kAchievements:
        case AppScreen::kTimer:
        case AppScreen::kAlarm:
            rotate_index(browse_index_, kRootScreens.size(), detents);
            screen_ = browse_screen();
            return {true, AppAction::kNone};

        case AppScreen::kRunning:
            rotate_index(browse_index_, kRootScreens.size(), detents);
            screen_ = browse_screen();
            return {true, AppAction::kNone};

        case AppScreen::kTimerSet:
            return {timer_.adjust_minutes(detents), AppAction::kNone};

        case AppScreen::kAlarmList:
            rotate_index(alarm_list_selected_index_, alarms_.count(), detents);
            return {alarms_.count() != 0U, AppAction::kNone};

        case AppScreen::kAlarmCreate:
            if (alarm_editor_field_ == 0U) {
                alarm_draft_.hour = static_cast<std::uint8_t>(
                    (static_cast<int>(alarm_draft_.hour) + detents % 24 + 24) % 24);
            } else if (alarm_editor_field_ == 1U) {
                int minute = static_cast<int>(alarm_draft_.minute) + detents;
                while (minute < 0) minute += 60;
                alarm_draft_.minute = static_cast<std::uint8_t>(minute % 60);
            } else {
                rotate_alarm_repeat(detents);
            }
            return {true, AppAction::kNone};

        case AppScreen::kAlarmEdit:
            if (alarm_editor_value_field_ == UINT8_MAX) {
                std::size_t field = alarm_editor_field_;
                rotate_index(field, 4U, detents);
                alarm_editor_field_ = static_cast<std::uint8_t>(field);
            } else if (alarm_editor_value_field_ == 0U) {
                alarm_draft_.hour = static_cast<std::uint8_t>(
                    (static_cast<int>(alarm_draft_.hour) + detents % 24 + 24) % 24);
            } else if (alarm_editor_value_field_ == 1U) {
                int minute = static_cast<int>(alarm_draft_.minute) + detents;
                while (minute < 0) minute += 60;
                alarm_draft_.minute = static_cast<std::uint8_t>(minute % 60);
            } else {
                rotate_alarm_repeat(detents);
            }
            return {true, AppAction::kNone};

        case AppScreen::kVolumeSetting:
            return {
                voice_volume_editor_.rotate(detents),
                AppAction::kVolumePreview,
            };

        case AppScreen::kBrightnessSetting:
            return {
                brightness_editor_.rotate(detents),
                AppAction::kBrightnessPreview,
            };

        case AppScreen::kSystemStatus:
            rotate_index(system_settings_index_, 4U, detents);
            return {true, AppAction::kNone};

        case AppScreen::kWifiSettings:
            rotate_index(wifi_entry_index_, wifi_entry_count_, detents);
            return {true, AppAction::kNone};

        case AppScreen::kSubjectMenu:
            rotate_index(subject_index_, data::subject_count(), detents);
            activity_index_ = 0U;
            return {true, AppAction::kNone};

        case AppScreen::kActivityMenu:
            rotate_index(
                activity_index_,
                data::subject_at(subject_index_).activity_count,
                detents);
            return {true, AppAction::kNone};

        case AppScreen::kSplash:
        case AppScreen::kReadyToStart:
        case AppScreen::kCompleteConfirm:
        case AppScreen::kCompleteFeedback:
        case AppScreen::kFocusRecovery:
        case AppScreen::kListening:
        case AppScreen::kVoiceSending:
        case AppScreen::kVoiceError:
        case AppScreen::kVoiceOverlay:
        case AppScreen::kDeviceInfo:
        case AppScreen::kWeeklySummary:
        case AppScreen::kTimerDetail:
        case AppScreen::kTimerCancelConfirm:
        case AppScreen::kTimerAlarm:
        case AppScreen::kAlarmDeleteConfirm:
        case AppScreen::kAlarmRinging:
            return {};
    }
    return {};
}

AppUpdate AppState::on_ec11_click(int64_t now_us)
{
    switch (screen_) {
        case AppScreen::kHome:
            return running_ ? set_screen(AppScreen::kRunning) : show_focus_selection();

        case AppScreen::kVoiceHome:
            screen_ = AppScreen::kListening;
            return {true, AppAction::kVoiceStart};

        case AppScreen::kSubjectMenu:
            activity_index_ = 0U;
            return set_screen(AppScreen::kActivityMenu);

        case AppScreen::kActivityMenu:
            return set_screen(AppScreen::kReadyToStart);

        case AppScreen::kSchedule:
            schedule_scroll_initialized_ = false;
            return set_screen(AppScreen::kScheduleDay);

        case AppScreen::kAchievements:
            return set_screen(AppScreen::kWeeklySummary);

        case AppScreen::kTimer:
            if (timer_.running() && timer_.pause(now_us)) {
                return {true, AppAction::kTimerPause};
            }
            if (timer_.paused() && timer_.resume(now_us)) {
                return {true, AppAction::kTimerResume};
            }
            timer_.begin_setting();
            return set_screen(AppScreen::kTimerSet);

        case AppScreen::kAlarm:
            alarm_list_selected_index_ = 0U;
            return set_screen(AppScreen::kAlarmList);

        case AppScreen::kAlarmList:
            return begin_alarm_edit();

        case AppScreen::kAlarmCreate:
            if (alarm_editor_field_ < 2U) ++alarm_editor_field_;
            return {true, AppAction::kNone};

        case AppScreen::kAlarmEdit:
            if (alarm_editor_value_field_ != UINT8_MAX) {
                if (alarm_editor_value_field_ == 0U) {
                    alarm_editor_value_field_ = 1U;
                } else {
                    alarm_editor_value_field_ = UINT8_MAX;
                }
            } else if (alarm_editor_field_ == 0U) {
                alarm_editor_value_field_ = 0U;
            } else if (alarm_editor_field_ == 1U) {
                alarm_editor_value_field_ = 2U;
            } else if (alarm_editor_field_ == 2U) {
                alarm_draft_.enabled = !alarm_draft_.enabled;
            } else {
                return set_screen(AppScreen::kAlarmDeleteConfirm);
            }
            return {true, AppAction::kNone};

        case AppScreen::kAlarmDeleteConfirm:
            return {};

        case AppScreen::kAlarmRinging:
            return dismiss_alarm_ring();

        case AppScreen::kTimerDetail:
            return set_screen(AppScreen::kTimer);

        case AppScreen::kTimerAlarm:
            timer_.dismiss_alarm();
            browse_index_ = root_index_of(AppScreen::kTimer);
            screen_ = AppScreen::kTimer;
            return {true, AppAction::kTimerAlarmStop};

        case AppScreen::kSystemStatus:
            switch (system_settings_index_) {
                case 0U:
                    voice_volume_editor_.begin(voice_volume_editor_.preview());
                    return set_screen(AppScreen::kVolumeSetting);
                case 1U:
                    brightness_editor_.begin(brightness_editor_.preview());
                    return set_screen(AppScreen::kBrightnessSetting);
                case 2U:
                    wifi_entry_index_ = 0U;
                    return set_screen(AppScreen::kWifiSettings);
                default:
                    return set_screen(AppScreen::kDeviceInfo);
            }

        case AppScreen::kVolumeSetting:
            voice_volume_editor_.confirm();
            screen_ = AppScreen::kSystemStatus;
            return {true, AppAction::kVolumeSave};

        case AppScreen::kBrightnessSetting:
            brightness_editor_.confirm();
            screen_ = AppScreen::kSystemStatus;
            return {true, AppAction::kBrightnessSave};

        case AppScreen::kWifiSettings:
            return {false, AppAction::kWifiActivate};


        case AppScreen::kRunning:
        case AppScreen::kReadyToStart:
        case AppScreen::kCompleteConfirm:
        case AppScreen::kScheduleDay:
        case AppScreen::kSplash:
        case AppScreen::kCompleteFeedback:
        case AppScreen::kFocusRecovery:
        case AppScreen::kListening:
        case AppScreen::kVoiceSending:
        case AppScreen::kVoiceResult:
        case AppScreen::kVoiceSpeaking:
        case AppScreen::kVoiceError:
        case AppScreen::kVoiceOverlay:
        case AppScreen::kTimerSet:
        case AppScreen::kTimerCancelConfirm:
        case AppScreen::kWeeklySummary:
        case AppScreen::kDeviceInfo:
            return {};
    }
    return {};
}

AppUpdate AppState::on_ec11_long_press(int64_t)
{
    if (screen_ != AppScreen::kHome &&
        screen_ != AppScreen::kSchedule &&
        screen_ != AppScreen::kAchievements &&
        screen_ != AppScreen::kTimer &&
        screen_ != AppScreen::kAlarm &&
        screen_ != AppScreen::kVoiceHome) {
        return {};
    }
    system_return_screen_ = screen_;
    system_settings_index_ = 0U;
    return set_screen(AppScreen::kSystemStatus);
}

AppUpdate AppState::on_green_short(int64_t now_us)
{
    if (screen_ == AppScreen::kTimerSet) {
        if (!timer_.start(now_us)) return {};
        browse_index_ = root_index_of(AppScreen::kTimer);
        screen_ = AppScreen::kTimer;
        return {true, AppAction::kTimerStart};
    }

    if (screen_ == AppScreen::kTimerCancelConfirm) {
        timer_.cancel();
        browse_index_ = root_index_of(AppScreen::kTimer);
        screen_ = AppScreen::kTimer;
        return {true, AppAction::kTimerCancel};
    }

    if (screen_ == AppScreen::kTimerAlarm) {
        timer_.dismiss_alarm();
        browse_index_ = root_index_of(AppScreen::kTimer);
        screen_ = AppScreen::kTimer;
        return {true, AppAction::kTimerAlarmStop};
    }

    if (screen_ == AppScreen::kAlarmList) {
        return begin_alarm_create();
    }

    if (screen_ == AppScreen::kAlarmCreate) {
        assign_manual_once_date(alarm_draft_, alarm_now_);
        if (!alarms_.add(alarm_draft_)) return {};
        select_alarm_model_index(alarms_.count() - 1U);
        screen_ = AppScreen::kAlarmList;
        return {true, AppAction::kAlarmCreated};
    }

    if (screen_ == AppScreen::kAlarmEdit) {
        assign_manual_once_date(alarm_draft_, alarm_now_);
        if (!alarms_.update(alarm_edit_model_index_, alarm_draft_)) return {};
        select_alarm_model_index(alarm_edit_model_index_);
        screen_ = AppScreen::kAlarmList;
        alarm_editor_value_field_ = UINT8_MAX;
        return {true, AppAction::kAlarmSave};
    }

    if (screen_ == AppScreen::kAlarmDeleteConfirm) {
        if (!alarms_.remove(alarm_edit_model_index_)) return {};
        alarm_list_selected_index_ = alarms_.count() == 0U
            ? 0U
            : std::min(alarm_list_selected_index_, alarms_.count() - 1U);
        screen_ = AppScreen::kAlarmList;
        return {true, AppAction::kAlarmDelete};
    }

    if (screen_ == AppScreen::kAlarmRinging) {
        return dismiss_alarm_ring();
    }

    if (screen_ == AppScreen::kVoiceHome) {
        screen_ = AppScreen::kListening;
        return {true, AppAction::kVoiceStart};
    }

    if (screen_ == AppScreen::kListening) {
        return {false, AppAction::kVoiceSubmit};
    }

    if (screen_ == AppScreen::kReadyToStart) {
        return start_selected_focus(now_us);
    }

    if (screen_ == AppScreen::kCompleteConfirm && running_) {
        return complete_running_focus(now_us);
    }

    return {};
}

AppUpdate AppState::on_red_short(int64_t)
{
    switch (screen_) {
        case AppScreen::kListening:
            return {false, AppAction::kVoiceCancel};
        case AppScreen::kVoiceSending:
            return {};
        case AppScreen::kVoiceSpeaking:
            return {false, AppAction::kVoicePlaybackCancel};
        case AppScreen::kRunning:
            return set_screen(AppScreen::kCompleteConfirm);
        case AppScreen::kCompleteConfirm:
            browse_index_ = 0U;
            return set_screen(AppScreen::kRunning);
        case AppScreen::kActivityMenu:
            return set_screen(AppScreen::kSubjectMenu);
        case AppScreen::kSubjectMenu:
            browse_index_ = root_index_of(AppScreen::kHome);
            return set_screen(AppScreen::kHome);
        case AppScreen::kReadyToStart:
            return set_screen(AppScreen::kActivityMenu);
        case AppScreen::kScheduleDay:
            return set_screen(AppScreen::kSchedule);
        case AppScreen::kWeeklySummary:
            browse_index_ = root_index_of(AppScreen::kAchievements);
            return set_screen(AppScreen::kAchievements);
        case AppScreen::kVoiceResult:
            show_voice_home();
            return {true, AppAction::kNone};
        case AppScreen::kVoiceHome:
            browse_index_ = root_index_of(AppScreen::kHome);
            return set_screen(AppScreen::kHome);
        case AppScreen::kSystemStatus:
            return set_screen(system_return_screen_);
        case AppScreen::kVolumeSetting:
            voice_volume_editor_.cancel();
            screen_ = AppScreen::kSystemStatus;
            return {true, AppAction::kVolumeRestore};
        case AppScreen::kBrightnessSetting:
            brightness_editor_.cancel();
            screen_ = AppScreen::kSystemStatus;
            return {true, AppAction::kBrightnessRestore};
        case AppScreen::kWifiSettings:
        case AppScreen::kDeviceInfo:
            return set_screen(AppScreen::kSystemStatus);
        case AppScreen::kTimerSet:
            browse_index_ = root_index_of(AppScreen::kTimer);
            return set_screen(AppScreen::kTimer);
        case AppScreen::kTimer:
            if (timer_.active()) {
                timer_.cancel();
                return {true, AppAction::kTimerCancel};
            }
            return {};
        case AppScreen::kTimerDetail:
            return set_screen(AppScreen::kTimerCancelConfirm);
        case AppScreen::kTimerCancelConfirm:
            return set_screen(AppScreen::kTimerDetail);
        case AppScreen::kTimerAlarm:
            timer_.dismiss_alarm();
            browse_index_ = root_index_of(AppScreen::kTimer);
            screen_ = AppScreen::kTimer;
            return {true, AppAction::kTimerAlarmStop};
        case AppScreen::kAlarmEdit:
        case AppScreen::kAlarmCreate:
            screen_ = AppScreen::kAlarmList;
            return {true, AppAction::kNone};
        case AppScreen::kAlarmDeleteConfirm:
            return set_screen(AppScreen::kAlarmEdit);
        case AppScreen::kAlarmList:
            show_alarm_root();
            return {true, AppAction::kNone};
        case AppScreen::kAlarmRinging:
            return dismiss_alarm_ring();
        case AppScreen::kSplash:
        case AppScreen::kHome:
        case AppScreen::kSchedule:
        case AppScreen::kAchievements:
        case AppScreen::kAlarm:
        case AppScreen::kCompleteFeedback:
        case AppScreen::kFocusRecovery:
        case AppScreen::kVoiceError:
        case AppScreen::kVoiceOverlay:
            return {};
    }
    return {};
}

AppUpdate AppState::dismiss_alarm_ring()
{
    if (screen_ != AppScreen::kAlarmRinging) return {};
    std::size_t index = 0U;
    if (alarms_.find_index_by_id(ringing_alarm_id_, index) &&
        alarms_.at(index).recurrence == AlarmRecurrence::kOnce) {
        alarms_.remove(index);
    }
    ringing_alarm_id_ = 0U;
    show_alarm_root();
    return {true, AppAction::kAlarmRingStop};
}

AppUpdate AppState::on_tick(int64_t now_us)
{
    if (timer_.update(now_us)) {
        timer_interrupted_screen_ = screen_;
        screen_ = AppScreen::kTimerAlarm;
        return {true, AppAction::kTimerAlarmStart};
    }

    if (screen_ == AppScreen::kCompleteFeedback &&
        now_us - feedback_start_us_ >= kCompletionFeedbackUs) {
        show_home();
        return {true, AppAction::kNone};
    }

    if (screen_ == AppScreen::kVoiceError && !voice_quota_exhausted_ &&
        now_us - voice_message_start_us_ >= kVoiceErrorUs) {
        show_voice_home();
        return {true, AppAction::kNone};
    }

    return {};
}

AppUpdate AppState::dismiss_feedback()
{
    if (screen_ != AppScreen::kCompleteFeedback) {
        return {};
    }
    show_home();
    return {true, AppAction::kNone};
}

AppUpdate AppState::show_voice_result(
    int64_t now_us,
    std::size_t line_count,
    std::size_t visible_line_count)
{
    voice_message_start_us_ = now_us;
    voice_response_top_line_ = 0U;
    voice_response_line_count_ = line_count;
    voice_response_max_scroll_ =
        visible_line_count > 0U && line_count > visible_line_count
            ? line_count - visible_line_count
            : 0U;
    voice_response_auto_follow_ = false;
    return set_screen(AppScreen::kVoiceResult);
}

AppUpdate AppState::show_voice_speaking()
{
    voice_response_top_line_ = 0U;
    voice_response_line_count_ = 0U;
    voice_response_max_scroll_ = 0U;
    voice_response_auto_follow_ = true;
    return set_screen(AppScreen::kVoiceSpeaking);
}

AppUpdate AppState::show_voice_sending()
{
    return set_screen(AppScreen::kVoiceSending);
}

AppUpdate AppState::show_voice_error(int64_t now_us)
{
    voice_quota_exhausted_ = false;
    voice_message_start_us_ = now_us;
    return set_screen(AppScreen::kVoiceError);
}

AppUpdate AppState::show_voice_quota_exhausted()
{
    voice_quota_exhausted_ = true;
    return set_screen(AppScreen::kVoiceError);
}

bool AppState::voice_quota_exhausted() const
{
    return voice_quota_exhausted_;
}

AppUpdate AppState::cancel_voice()
{
    if (screen_ != AppScreen::kListening) {
        return {};
    }
    show_voice_home();
    return {true, AppAction::kNone};
}

AppUpdate AppState::cancel_voice_sending()
{
    if (screen_ != AppScreen::kVoiceSending) return {};
    show_voice_home();
    return {true, AppAction::kNone};
}

AppUpdate AppState::cancel_voice_playback()
{
    if (screen_ != AppScreen::kVoiceSpeaking) return {};
    show_voice_home();
    return {true, AppAction::kNone};
}

void AppState::configure_schedule(std::size_t item_count, std::size_t current_index)
{
    schedule_count_ = item_count;
    schedule_current_index_ = item_count == 0U
        ? 0U
        : (current_index < item_count ? current_index : item_count - 1U);
}

void AppState::configure_schedule_day_scroll(
    std::size_t maximum_scroll_px,
    std::size_t initial_scroll_px,
    std::size_t step_px)
{
    schedule_max_scroll_px_ = maximum_scroll_px;
    schedule_scroll_step_px_ = std::max<std::size_t>(1U, step_px);
    if (!schedule_scroll_initialized_) {
        schedule_scroll_px_ = std::min(initial_scroll_px, maximum_scroll_px);
        schedule_scroll_initialized_ = true;
    } else {
        schedule_scroll_px_ = std::min(schedule_scroll_px_, maximum_scroll_px);
    }
}

void AppState::configure_voice_volume(std::uint8_t percent)
{
    if (screen_ != AppScreen::kVolumeSetting) {
        voice_volume_editor_.begin(percent);
    }
}

void AppState::configure_brightness(std::uint8_t percent)
{
    if (screen_ != AppScreen::kBrightnessSetting) {
        brightness_editor_.begin(percent);
    }
}

void AppState::configure_wifi_entry_count(std::size_t count)
{
    wifi_entry_count_ = std::max<std::size_t>(1U, count);
    wifi_entry_index_ = std::min(wifi_entry_index_, wifi_entry_count_ - 1U);
}

void AppState::configure_timer_last_minutes(std::uint16_t minutes)
{
    timer_.configure_last_minutes(minutes);
}

void AppState::show_focus_recovery()
{
    running_ = false;
    focus_start_us_ = 0;
    screen_ = AppScreen::kFocusRecovery;
}

bool AppState::restore_active_focus(
    const char* activity_code,
    std::uint32_t elapsed,
    std::int64_t now_us)
{
    if (running_ || activity_code == nullptr || activity_code[0] == '\0') return false;
    for (std::size_t subject = 0U; subject < data::subject_count(); ++subject) {
        const auto& definition = data::subject_at(subject);
        for (std::size_t activity = 0U; activity < definition.activity_count; ++activity) {
            if (std::strcmp(definition.activities[activity].code, activity_code) != 0) continue;
            subject_index_ = subject;
            activity_index_ = activity;
            running_ = true;
            focus_start_us_ = now_us - static_cast<std::int64_t>(elapsed) * 1000000LL;
            browse_index_ = root_index_of(AppScreen::kHome);
            return true;
        }
    }
    return false;
}

bool AppState::clear_active_focus_from_backend()
{
    if (!running_) return false;
    running_ = false;
    focus_start_us_ = 0;
    return true;
}

AppUpdate AppState::start_timer_from_voice(std::uint16_t minutes, std::int64_t now_us)
{
    if (minutes < kMinimumTimerMinutes || minutes > kMaximumTimerMinutes) return {};
    timer_.cancel();
    timer_.configure_last_minutes(minutes);
    timer_.begin_setting();
    if (!timer_.start(now_us)) return {};
    browse_index_ = root_index_of(AppScreen::kTimer);
    screen_ = AppScreen::kTimer;
    return {true, AppAction::kTimerStart};
}

bool AppState::restore_timer_running_from_sleep(
    std::uint16_t duration_minutes,
    std::uint32_t remaining_seconds,
    std::int64_t now_us)
{
    return timer_.restore_running(duration_minutes, remaining_seconds, now_us);
}

bool AppState::restore_timer_paused_from_sleep(
    std::uint16_t duration_minutes,
    std::uint32_t remaining_seconds)
{
    return timer_.restore_paused(duration_minutes, remaining_seconds);
}

bool AppState::restore_timer_ringing_from_sleep(std::uint16_t duration_minutes)
{
    if (!timer_.restore_ringing(duration_minutes)) return false;
    timer_interrupted_screen_ = AppScreen::kHome;
    screen_ = AppScreen::kTimerAlarm;
    return true;
}

AppUpdate AppState::start_focus_from_voice(
    const char* subject_code,
    const char* activity_code,
    std::int64_t now_us)
{
    if (running_ || subject_code == nullptr || activity_code == nullptr) return {};
    for (std::size_t subject = 0U; subject < data::subject_count(); ++subject) {
        const auto& definition = data::subject_at(subject);
        if (std::strcmp(definition.code, subject_code) != 0) continue;
        for (std::size_t activity = 0U; activity < definition.activity_count; ++activity) {
            if (std::strcmp(definition.activities[activity].code, activity_code) != 0) continue;
            subject_index_ = subject;
            activity_index_ = activity;
            running_ = true;
            focus_start_us_ = now_us;
            last_completed_ = {};
            browse_index_ = root_index_of(AppScreen::kHome);
            screen_ = AppScreen::kHome;
            return {true, AppAction::kStart};
        }
    }
    return {};
}

AppUpdate AppState::stop_focus_from_voice(std::int64_t now_us)
{
    if (!running_) return {};
    last_completed_.activity = &selected_activity();
    last_completed_.duration_seconds = elapsed_seconds(now_us);
    last_completed_.completed = true;
    running_ = false;
    browse_index_ = root_index_of(AppScreen::kHome);
    screen_ = AppScreen::kHome;
    return {true, AppAction::kComplete};
}

void AppState::rollback_focus_start_from_voice()
{
    running_ = false;
    focus_start_us_ = 0;
    show_voice_home();
}

void AppState::rollback_focus_start()
{
    running_ = false;
    focus_start_us_ = 0;
    last_completed_ = {};
    screen_ = AppScreen::kReadyToStart;
}

void AppState::rollback_focus_completion(std::int64_t now_us)
{
    if (!last_completed_.completed || last_completed_.activity == nullptr) return;
    running_ = true;
    focus_start_us_ = now_us -
        static_cast<std::int64_t>(last_completed_.duration_seconds) * 1000000LL;
    last_completed_ = {};
    screen_ = AppScreen::kCompleteConfirm;
}

AppUpdate AppState::add_alarm_from_voice(
    std::uint8_t hour,
    std::uint8_t minute,
    AlarmRecurrence recurrence,
    const char* date,
    std::uint8_t weekday_mask,
    const char* label)
{
    AlarmEntry entry{};
    entry.hour = hour;
    entry.minute = minute;
    entry.recurrence = recurrence;
    entry.weekday_mask = weekday_mask;
    entry.enabled = true;
    std::snprintf(entry.once_date, sizeof(entry.once_date), "%s", date != nullptr ? date : "");
    std::snprintf(entry.label, sizeof(entry.label), "%s",
                  label != nullptr && label[0] != '\0' ? label : "闹钟");
    if (!alarms_.add(entry)) return {};
    show_alarm_root();
    return {true, AppAction::kAlarmCreated};
}

AppUpdate AppState::remove_alarm_from_voice(
    std::uint8_t hour,
    std::uint8_t minute,
    AlarmRecurrence recurrence,
    const char* date,
    std::uint8_t weekday_mask,
    std::uint32_t& removed_id,
    std::size_t& match_count)
{
    removed_id = 0U;
    match_count = 0U;
    for (std::size_t index = 0U; index < alarms_.count(); ++index) {
        const AlarmEntry& entry = alarms_.at(index);
        if (entry.hour != hour || entry.minute != minute ||
            entry.recurrence != recurrence) continue;
        if (recurrence == AlarmRecurrence::kOnce &&
            std::strcmp(entry.once_date, date != nullptr ? date : "") != 0) continue;
        if (recurrence == AlarmRecurrence::kWeekly &&
            entry.weekday_mask != weekday_mask) continue;
        removed_id = entry.id;
        ++match_count;
    }
    if (match_count != 1U || removed_id == 0U ||
        !alarms_.remove_by_id(removed_id)) return {};
    if (alarms_.count() == 0U) {
        alarm_list_selected_index_ = 0U;
    } else {
        alarm_list_selected_index_ = std::min(
            alarm_list_selected_index_, alarms_.count() - 1U);
    }
    show_alarm_root();
    return {true, AppAction::kAlarmDelete};
}

AppUpdate AppState::check_alarm_due(
    const char* yyyy_mm_dd,
    std::uint8_t weekday_index,
    std::uint8_t hour,
    std::uint8_t minute,
    std::uint32_t minute_key)
{
    if (screen_ == AppScreen::kAlarmRinging || screen_ == AppScreen::kTimerAlarm) return {};
    std::size_t index = 0U;
    if (!alarms_.due(
            yyyy_mm_dd, weekday_index, hour, minute, minute_key, &index)) return {};
    ringing_alarm_id_ = alarms_.at(index).id;
    alarms_.mark_fired(index, minute_key);
    ringing_alarm_index_ = index;
    alarm_interrupted_screen_ = screen_;
    screen_ = AppScreen::kAlarmRinging;
    return {true, AppAction::kAlarmRingStart};
}

AppUpdate AppState::cleanup_expired_alarms(
    const char* yyyy_mm_dd,
    std::uint8_t hour,
    std::uint8_t minute)
{
    if (screen_ == AppScreen::kAlarmRinging) return {};
    const std::size_t removed = alarms_.cleanup_expired_once(
        yyyy_mm_dd, hour, minute);
    if (removed == 0U) return {};
    if (alarms_.count() == 0U) {
        alarm_list_selected_index_ = 0U;
    } else {
        alarm_list_selected_index_ = std::min(
            alarm_list_selected_index_, alarms_.count() - 1U);
    }
    return {true, AppAction::kAlarmCleanup};
}

void AppState::configure_alarms(const AlarmPersistedData& data)
{
    alarms_.import_data(data);
}

std::size_t AppState::remove_all_alarms()
{
    alarm_list_selected_index_ = 0U;
    return alarms_.remove_all();
}

void AppState::configure_alarm_now(const AlarmNow& now)
{
    alarm_now_ = now;
    if (alarms_.count() == 0U) alarm_list_selected_index_ = 0U;
}

AppScreen AppState::screen() const
{
    return screen_;
}

bool AppState::running() const
{
    return running_;
}

std::size_t AppState::subject_index() const
{
    return subject_index_;
}

std::size_t AppState::activity_index() const
{
    return activity_index_;
}

std::size_t AppState::schedule_scroll_px() const
{
    return schedule_scroll_px_;
}

std::size_t AppState::voice_response_top_line() const
{
    return voice_response_top_line_;
}

std::size_t AppState::voice_response_line_count() const
{
    return voice_response_line_count_;
}


std::size_t AppState::voice_response_max_scroll() const
{
    return voice_response_max_scroll_;
}

std::uint8_t AppState::voice_volume_percent() const
{
    return voice_volume_editor_.preview();
}

std::uint8_t AppState::original_voice_volume_percent() const
{
    return voice_volume_editor_.original();
}

std::uint8_t AppState::brightness_percent() const
{
    return brightness_editor_.preview();
}

std::uint8_t AppState::original_brightness_percent() const
{
    return brightness_editor_.original();
}

std::size_t AppState::system_settings_index() const
{
    return system_settings_index_;
}

std::size_t AppState::wifi_entry_index() const
{
    return wifi_entry_index_;
}

std::uint16_t AppState::timer_last_minutes() const { return timer_.last_minutes(); }
std::uint16_t AppState::timer_selected_minutes() const { return timer_.selected_minutes(); }
std::uint16_t AppState::timer_duration_minutes() const { return timer_.duration_minutes(); }
std::int64_t AppState::timer_end_us() const { return timer_.end_us(); }
std::int64_t AppState::timer_paused_remaining_us() const
{
    return timer_.paused_remaining_us();
}
std::uint32_t AppState::timer_remaining_seconds(std::int64_t now_us) const
{
    return timer_.remaining_seconds(now_us);
}
bool AppState::timer_running() const { return timer_.running(); }
bool AppState::timer_paused() const { return timer_.paused(); }
bool AppState::timer_active() const { return timer_.active(); }
bool AppState::timer_alarm_active() const { return timer_.alarm_active(); }
AppScreen AppState::timer_interrupted_screen() const { return timer_interrupted_screen_; }

bool AppState::voice_response_auto_follow() const
{
    return voice_response_auto_follow_;
}

void AppState::update_voice_response_layout(
    std::size_t line_count,
    std::size_t visible_line_count)
{
    const std::size_t new_max_scroll = line_count > visible_line_count
        ? line_count - visible_line_count
        : 0U;
    if (voice_response_auto_follow_) {
        voice_response_top_line_ = new_max_scroll;
    } else {
        voice_response_top_line_ = std::min(
            voice_response_top_line_, new_max_scroll);
    }
    voice_response_line_count_ = line_count;
    voice_response_max_scroll_ = new_max_scroll;
    if (screen_ == AppScreen::kVoiceSpeaking &&
        voice_response_top_line_ == new_max_scroll) {
        voice_response_auto_follow_ = true;
    }
}

const data::SubjectDefinition& AppState::selected_subject() const
{
    return data::subject_at(subject_index_);
}

const data::ActivityDefinition& AppState::selected_activity() const
{
    return data::activity_at(subject_index_, activity_index_);
}

uint32_t AppState::elapsed_seconds(int64_t now_us) const
{
    if (running_ && now_us > focus_start_us_) {
        return static_cast<uint32_t>((now_us - focus_start_us_) / 1000000LL);
    }
    return last_completed_.completed ? last_completed_.duration_seconds : 0U;
}

uint32_t AppState::feedback_elapsed_ms(int64_t now_us) const
{
    if (screen_ != AppScreen::kCompleteFeedback || now_us <= feedback_start_us_) {
        return 0U;
    }
    return static_cast<uint32_t>((now_us - feedback_start_us_) / 1000LL);
}

const CompletedFocus& AppState::last_completed() const
{
    return last_completed_;
}

const AlarmModel& AppState::alarms() const { return alarms_; }
const AlarmEntry& AppState::alarm_draft() const { return alarm_draft_; }
const AlarmNow& AppState::alarm_now() const { return alarm_now_; }
std::size_t AppState::alarm_list_selected_index() const
{
    return alarm_list_selected_index_;
}
std::size_t AppState::alarm_selected_model_index() const
{
    std::array<std::size_t, kMaximumAlarms> order{};
    const std::size_t count = alarms_.sorted_indices(alarm_now_, order);
    return count == 0U ? 0U : order[std::min(alarm_list_selected_index_, count - 1U)];
}
std::uint8_t AppState::alarm_editor_field() const { return alarm_editor_field_; }
std::uint8_t AppState::alarm_editor_value_field() const
{
    return alarm_editor_value_field_;
}
std::size_t AppState::ringing_alarm_index() const { return ringing_alarm_index_; }
AppScreen AppState::alarm_interrupted_screen() const { return alarm_interrupted_screen_; }

const char* app_screen_name(AppScreen screen)
{
    switch (screen) {
        case AppScreen::kSplash: return "SPLASH";
        case AppScreen::kHome: return "HOME";
        case AppScreen::kVoiceHome: return "VOICE_HOME";
        case AppScreen::kSubjectMenu: return "SUBJECT_MENU";
        case AppScreen::kActivityMenu: return "ACTIVITY_MENU";
        case AppScreen::kReadyToStart: return "READY_TO_START";
        case AppScreen::kRunning: return "RUNNING";
        case AppScreen::kCompleteConfirm: return "COMPLETE_CONFIRM";
        case AppScreen::kCompleteFeedback: return "COMPLETE_FEEDBACK";
        case AppScreen::kFocusRecovery: return "FOCUS_RECOVERY";
        case AppScreen::kSchedule: return "SCHEDULE";
        case AppScreen::kScheduleDay: return "SCHEDULE_DAY";
        case AppScreen::kAchievements: return "ACHIEVEMENTS";
        case AppScreen::kWeeklySummary: return "WEEKLY_SUMMARY";
        case AppScreen::kTimer: return "TIMER";
        case AppScreen::kTimerSet: return "TIMER_SET";
        case AppScreen::kTimerDetail: return "TIMER_DETAIL";
        case AppScreen::kTimerCancelConfirm: return "TIMER_CANCEL_CONFIRM";
        case AppScreen::kTimerAlarm: return "TIMER_ALARM";
        case AppScreen::kAlarm: return "ALARM";
        case AppScreen::kAlarmList: return "ALARM_LIST";
        case AppScreen::kAlarmCreate: return "ALARM_CREATE";
        case AppScreen::kAlarmEdit: return "ALARM_EDIT";
        case AppScreen::kAlarmDeleteConfirm: return "ALARM_DELETE_CONFIRM";
        case AppScreen::kAlarmRinging: return "ALARM_RINGING";
        case AppScreen::kSystemStatus: return "SYSTEM_STATUS";
        case AppScreen::kVolumeSetting: return "VOLUME_SETTING";
        case AppScreen::kBrightnessSetting: return "BRIGHTNESS_SETTING";
        case AppScreen::kWifiSettings: return "WIFI_SETTINGS";
        case AppScreen::kDeviceInfo: return "DEVICE_INFO";
        case AppScreen::kListening: return "LISTENING";
        case AppScreen::kVoiceSending: return "VOICE_SENDING";
        case AppScreen::kVoiceResult: return "VOICE_RESULT";
        case AppScreen::kVoiceSpeaking: return "VOICE_SPEAKING";
        case AppScreen::kVoiceError: return "VOICE_ERROR";
        case AppScreen::kVoiceOverlay: return "VOICE_OVERLAY";
    }
    return "UNKNOWN";
}

}  // namespace spark::app
