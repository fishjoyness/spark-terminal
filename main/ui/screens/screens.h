#pragma once

#include "ui/canvas.h"
#include "ui/ui_types.h"
#include "app/alarm_model.h"

namespace spark::ui::screens {

void draw_splash(Canvas& canvas);
inline constexpr const char* kGoodbyeText = "Goodbye Spark";
inline constexpr int kGoodbyeTextSize = 28;
inline constexpr FontWeight kGoodbyeTextWeight = FontWeight::kBold;
inline constexpr int kGoodbyeTextCenterX = 160;
inline constexpr int kGoodbyeTextBaselineY = 198;
void draw_goodbye(Canvas& canvas);
void draw_sleep_blocked(Canvas& canvas, const char* detail);
inline constexpr Rect kHeaderRect{0, 0, 320, 41};
void draw_header(Canvas& canvas, const HeaderModel& header);
// The generated UI font contains a dedicated 65 px regular face for
// 0123456789:. Keep the HOME clock bound to that exact style: font lookup is
// intentionally exact for large glyphs and a size/weight mismatch renders
// nothing rather than silently substituting a small font.
inline constexpr int kHomeCurrentTimeTextSize = 65;
inline constexpr FontWeight kHomeCurrentTimeFontWeight = FontWeight::kRegular;
inline constexpr int kHomeCurrentTimeBaselineY = 112;
inline constexpr int kHomeBodyTextSize = 18;
inline constexpr int kHomeSlotBaselineY = 178;
inline constexpr int kHomeSlotTaskGap = 16;
inline constexpr int kHomeSlotTaskMaximumWidth = 170;
// The generated subset contains 0123456789: at 38 px regular. Font lookup is
// exact, so the HOME focus elapsed timer must use this real face rather than
// the old, missing 23 px bold request.
inline constexpr int kHomeFocusElapsedTextSize = 38;
inline constexpr FontWeight kHomeFocusElapsedFontWeight = FontWeight::kRegular;

struct HomeTimeBounds {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

HomeTimeBounds home_time_bounds(const Canvas& canvas, const char* time_text);
const char* home_current_slot_text(const PlanModel& current_plan);
void draw_home(
    Canvas& canvas,
    const HeaderModel& header,
    const PlanModel& current_plan,
    const FocusModel& focus,
    bool focus_running,
    const char* data_status);
inline constexpr Rect kHomeFocusElapsedRect{55, 188, 210, 46};
void draw_home_focus_elapsed(Canvas& canvas, const char* elapsed);
void draw_voice_home(Canvas& canvas, const HeaderModel& header, const char* data_status);
void draw_running(Canvas& canvas, const DemoModel& model);
inline constexpr Rect kRunningTimerRect{24, 153, 272, 47};
void draw_running_timer(Canvas& canvas, const char* elapsed);
void draw_schedule(
    Canvas& canvas,
    const HeaderModel& header,
    const ScheduleItem* items,
    std::size_t item_count,
    std::size_t current_index,
    const char* data_status);
void draw_schedule_day(
    Canvas& canvas,
    const HeaderModel& header,
    const ScheduleItem* items,
    std::size_t item_count,
    std::size_t current_index,
    int scroll_px,
    const char* data_status);
void draw_achievement(Canvas& canvas, const DemoModel& model);
void draw_weekly_summary(
    Canvas& canvas,
    const HeaderModel& header,
    const WeeklySummaryModel& weekly,
    const char* data_status);
void draw_timer_root(
    Canvas& canvas,
    const HeaderModel& header,
    std::uint16_t duration_minutes,
    bool running,
    bool paused,
    std::uint32_t remaining_seconds);
void draw_timer_set(
    Canvas& canvas,
    const HeaderModel& header,
    std::uint16_t selected_minutes);
void draw_timer_detail(
    Canvas& canvas,
    const HeaderModel& header,
    std::uint32_t remaining_seconds);
void draw_timer_cancel_confirm(
    Canvas& canvas,
    const HeaderModel& header,
    std::uint32_t remaining_seconds);
void draw_timer_alarm(
    Canvas& canvas,
    const HeaderModel& header,
    std::uint16_t duration_minutes);
void draw_alarm_root(
    Canvas& canvas,
    const HeaderModel& header,
    const app::AlarmModel& alarms,
    const app::AlarmNow& now);
void draw_alarm_list(
    Canvas& canvas,
    const HeaderModel& header,
    const app::AlarmModel& alarms,
    const app::AlarmNow& now,
    std::size_t selected_index);
void draw_alarm_create(
    Canvas& canvas,
    const HeaderModel& header,
    const app::AlarmEntry& draft,
    std::uint8_t editor_field);
void draw_alarm_edit(
    Canvas& canvas,
    const HeaderModel& header,
    const app::AlarmEntry& draft,
    std::uint8_t editor_field,
    std::uint8_t editor_value_field);
void draw_alarm_delete_confirm(
    Canvas& canvas,
    const HeaderModel& header,
    const app::AlarmEntry& alarm);
void draw_alarm_ringing(
    Canvas& canvas,
    const HeaderModel& header,
    const app::AlarmEntry& alarm);
inline constexpr Rect kTimerCountdownRect{36, 84, 248, 90};
void draw_timer_countdown(Canvas& canvas, std::uint32_t remaining_seconds);
void draw_system_settings(
    Canvas& canvas,
    const HeaderModel& header,
    std::size_t selected_index);
void draw_volume_setting(
    Canvas& canvas,
    const HeaderModel& header,
    std::uint8_t volume_percent);
void draw_brightness_setting(
    Canvas& canvas,
    const HeaderModel& header,
    std::uint8_t brightness_percent);

struct WifiSettingsItem {
    const char* ssid = nullptr;
    bool saved = false;
    bool connected = false;
};

void draw_wifi_settings(
    Canvas& canvas,
    const HeaderModel& header,
    const WifiSettingsItem* items,
    std::size_t item_count,
    std::size_t selected_index,
    const char* status_text);

struct DeviceInfoModel {
    const char* firmware = nullptr;
    const char* ssid = nullptr;
    const char* network = nullptr;
    const char* backend = nullptr;
    const char* ip = nullptr;
    const char* sync = nullptr;
};

void draw_device_info(
    Canvas& canvas,
    const HeaderModel& header,
    const DeviceInfoModel& info);
inline constexpr int kDeviceInfoTextSize = 14;
inline constexpr int kDeviceInfoLabelX = 20;
inline constexpr int kDeviceInfoLabelColumnWidth = 72;
inline constexpr int kDeviceInfoValueX = 108;
inline constexpr int kDeviceInfoValueColumnWidth = 192;
void draw_subject_menu(
    Canvas& canvas,
    const HeaderModel& header,
    const MenuItem* items,
    std::size_t item_count,
    std::size_t selected_index);
void draw_activity_menu(
    Canvas& canvas,
    const HeaderModel& header,
    const char* subject_name,
    const MenuItem* items,
    std::size_t item_count,
    std::size_t selected_index);
void draw_ready_to_start(Canvas& canvas, const HeaderModel& header,
                         const char* focus_label, SubjectColor color);
void draw_complete_confirm(Canvas& canvas, const DemoModel& model);
void draw_focus_recovery(Canvas& canvas, const char* activity, const char* elapsed);
void draw_completion_feedback(Canvas& canvas, const DemoModel& model, uint32_t elapsed_ms);
void draw_voice_page(Canvas& canvas, const VoicePageModel& model);
inline constexpr Rect kVoiceResponseViewportRect{20, 82, 280, 144};
inline constexpr int kVoiceResponseTextX = 24;
inline constexpr int kVoiceResponseTextWidth = 272;
inline constexpr int kVoiceResponseTextSize = 18;
inline constexpr int kVoiceResponseLineHeight = 23;
inline constexpr std::size_t kVoiceResponseVisibleLineCount = 6U;
void draw_voice_response_viewport(Canvas& canvas, const VoicePageModel& model);
inline constexpr Rect kVoiceTimerRect{80, 125, 160, 43};
void draw_voice_listening_timer(Canvas& canvas, const char* elapsed);
inline constexpr Rect kVoiceListeningDynamicRect{24, 132, 272, 68};
void draw_voice_listening_activity(
    Canvas& canvas,
    const char* elapsed,
    std::uint8_t audio_level,
    std::uint32_t animation_ms);
inline constexpr Rect kVoiceSendingAnimationRect{108, 82, 104, 82};
void draw_voice_sending_animation(Canvas& canvas, std::uint32_t animation_ms);
inline constexpr Rect kVoiceSpeakingAnimationRect{244, 45, 60, 34};
void draw_voice_speaking_animation(Canvas& canvas, std::uint32_t animation_ms);
void draw_ambient(Canvas& canvas, const DemoModel& model);
void draw_ble_provisioning(Canvas& canvas, const char* device_name,
                           const char* verification_code);
void draw_wifi_unavailable(Canvas& canvas);
void draw_device_not_paired(Canvas& canvas);

}  // namespace spark::ui::screens
