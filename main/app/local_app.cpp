#include "app/local_app.h"

#include "app/deep_sleep_runtime.h"
#include "deep_sleep_config.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "data/activity_catalog.h"
#include "app/terminal_sync_model.h"
#include "app/voice_capture_metrics.h"
#include "app/voice_button_priority.h"
#include "audio/voice_volume.h"
#include "pins.h"
#include "ui/screens/screens.h"
#include "ui/schedule_layout.h"
#include "ui/text_viewport.h"
#include "ui/voice_animation.h"

#if SPARK_BLE_PROVISIONING
#include "connectivity/terminal_connectivity.h"
#endif

#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_sleep.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

namespace spark::app {
namespace {

constexpr char kTag[] = "spark_local_app";
constexpr int kPollIntervalMs = 10;
constexpr int64_t kFeedbackFrameIntervalUs = 50LL * 1000LL;
// Dashboard freshness does not justify a continuous TLS allocation cycle on
// this memory-constrained target. Thirty seconds also prevents a slower sync
// from being followed immediately by a queued periodic duplicate.
constexpr int64_t kDashboardPollIntervalUs = 30LL * 1000LL * 1000LL;

bool is_root_screen(AppScreen screen)
{
    return screen == AppScreen::kHome ||
           screen == AppScreen::kSchedule ||
           screen == AppScreen::kAchievements ||
           screen == AppScreen::kTimer ||
           screen == AppScreen::kAlarm ||
           screen == AppScreen::kVoiceHome;
}

bool parse_alarm_now(const TerminalSnapshot& snapshot, AlarmNow& now)
{
    unsigned year_value = 0U;
    unsigned month_value = 0U;
    unsigned day_value = 0U;
    unsigned hour_value = 0U;
    unsigned minute_value = 0U;
    if (std::sscanf(snapshot.business_date, "%4u-%2u-%2u",
                    &year_value, &month_value, &day_value) != 3 ||
        std::sscanf(snapshot.date_and_weekday, "%2u/%2u", &month_value, &day_value) != 2 ||
        std::sscanf(snapshot.time, "%2u:%2u", &hour_value, &minute_value) != 2 ||
        month_value < 1U || month_value > 12U || day_value < 1U || day_value > 31U ||
        year_value < 2000U || year_value > 9999U ||
        hour_value > 23U || minute_value > 59U) return false;
    constexpr const char* names[] = {"周一", "周二", "周三", "周四", "周五", "周六", "周日"};
    bool weekday_found = false;
    for (std::uint8_t index = 0U; index < 7U; ++index) {
        if (std::strstr(snapshot.date_and_weekday, names[index]) == nullptr) continue;
        now.weekday = index;
        weekday_found = true;
        break;
    }
    if (!weekday_found) return false;
    now.month = static_cast<std::uint8_t>(month_value);
    now.day = static_cast<std::uint8_t>(day_value);
    now.hour = static_cast<std::uint8_t>(hour_value);
    now.minute = static_cast<std::uint8_t>(minute_value);
    now.year = static_cast<std::uint16_t>(year_value);
    now.valid = true;
    return true;
}

bool parse_alarm_clock(
    const TerminalSnapshot& snapshot,
    char date[6],
    std::uint8_t& weekday,
    std::uint8_t& hour,
    std::uint8_t& minute,
    std::uint32_t& minute_key)
{
    AlarmNow now{};
    if (!parse_alarm_now(snapshot, now)) return false;
    date[0] = static_cast<char>('0' + now.month / 10U);
    date[1] = static_cast<char>('0' + now.month % 10U);
    date[2] = '/';
    date[3] = static_cast<char>('0' + now.day / 10U);
    date[4] = static_cast<char>('0' + now.day % 10U);
    date[5] = '\0';
    weekday = now.weekday;
    hour = now.hour;
    minute = now.minute;
    const unsigned month_value = now.month;
    const unsigned day_value = now.day;
    const unsigned hour_value = now.hour;
    const unsigned minute_value = now.minute;
    minute_key = ((month_value * 32U + day_value) * 24U + hour_value) * 60U + minute_value;
    return true;
}

const char* alarm_repeat_log_name(AlarmRecurrence recurrence, std::uint8_t weekday_mask)
{
    if (recurrence == AlarmRecurrence::kDaily) return "DAILY";
    if (recurrence == AlarmRecurrence::kWeekly) {
        return weekday_mask == 0x1FU ? "WORKDAYS" : "WEEKLY";
    }
    return "ONCE";
}
#if SPARK_VOICE_ENABLED
constexpr int64_t kListeningFrameIntervalUs = 120LL * 1000LL;
constexpr int64_t kSendingFrameIntervalUs = 120LL * 1000LL;
#endif
#if SPARK_BLE_PROVISIONING
constexpr int64_t kWifiNoticeDelayUs = 15LL * 1000LL * 1000LL;
#endif

void log_main_stack_hwm(const char* stage)
{
    ESP_LOGI(
        kTag,
        "MAIN_STACK_HWM stage=%s bytes=%u configured=%u",
        stage,
        static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)),
        static_cast<unsigned>(CONFIG_ESP_MAIN_TASK_STACK_SIZE));
}

void format_elapsed(char* output, std::size_t size, uint32_t total_seconds)
{
    const uint32_t hours = total_seconds / 3600U;
    const uint32_t minutes = (total_seconds / 60U) % 60U;
    const uint32_t seconds = total_seconds % 60U;
    if (hours == 0U) {
        std::snprintf(output, size, "%02lu:%02lu",
                      static_cast<unsigned long>(minutes),
                      static_cast<unsigned long>(seconds));
    } else {
        std::snprintf(output, size, "%02lu:%02lu:%02lu",
                      static_cast<unsigned long>(hours),
                      static_cast<unsigned long>(minutes),
                      static_cast<unsigned long>(seconds));
    }
}

#if SPARK_VOICE_ENABLED
void format_voice_elapsed(char* output, std::size_t size, uint32_t elapsed_ms)
{
    const uint32_t total_seconds =
        std::min(elapsed_ms, VoiceRecorder::kMaxDurationMs) / 1000U;
    std::snprintf(
        output,
        size,
        "%02lu:%02lu / 00:45",
        static_cast<unsigned long>(total_seconds / 60U),
        static_cast<unsigned long>(total_seconds % 60U));
}

void log_voice_heap_state(const char* stage)
{
    ESP_LOGI(
        kTag,
        "VOICE_HEAP stage=%s internalFree=%u internalMin=%u internalLargest=%u "
        "dmaFree=%u dmaMin=%u dmaLargest=%u psramFree=%u psramMin=%u "
        "psramLargest=%u stackHwm=%u",
        stage,
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
        static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)),
        static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)),
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA)),
        static_cast<unsigned>(heap_caps_get_minimum_free_size(
            MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA)),
        static_cast<unsigned>(heap_caps_get_largest_free_block(
            MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA)),
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)),
        static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM)),
        static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM)),
        static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
}
#endif

}  // namespace

LocalApp::LocalApp(ui::Ui& ui, SnapshotProvider& provider)
    : ui_(ui),
      provider_(provider),
      encoder_(pins::kEc11A, pins::kEc11B, pins::kEc11Button),
      buttons_(pins::kGreenButton, pins::kRedButton)
{
    prepare_menu_items();
}

bool LocalApp::present_frame(const char* phase)
{
    if (ui_.present()) return true;
    ESP_LOGE(
        kTag,
        "UI_PRESENT_FAILED phase=%s mode=FULL free8=%u min8=%u freePsram=%u action=KEEP_RUNNING",
        phase != nullptr ? phase : "UNKNOWN",
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_8BIT)),
        static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT)),
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
    return false;
}

bool LocalApp::present_region(ui::Rect region, const char* phase)
{
    if (ui_.present(region)) return true;
    ESP_LOGE(
        kTag,
        "UI_PRESENT_FAILED phase=%s mode=REGION x=%d y=%d w=%d h=%d free8=%u min8=%u freePsram=%u action=KEEP_RUNNING",
        phase != nullptr ? phase : "UNKNOWN",
        region.x, region.y, region.width, region.height,
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_8BIT)),
        static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT)),
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
    return false;
}

void LocalApp::prepare_menu_items()
{
    for (std::size_t index = 0; index < data::subject_count(); ++index) {
        subject_items_[index] = {
            data::subject_at(index).name,
            ui::subject_color_for_order(index),
        };
    }
}

const char* LocalApp::focus_label_for_code(const char* activity_code) const
{
    if (activity_code == nullptr) return "学习任务";
    for (std::size_t subject = 0U; subject < data::subject_count(); ++subject) {
        const auto& definition = data::subject_at(subject);
        for (std::size_t activity = 0U; activity < definition.activity_count; ++activity) {
            if (std::strcmp(definition.activities[activity].code, activity_code) == 0) {
                return definition.activities[activity].focus_label;
            }
        }
    }
    return "学习任务";
}

void LocalApp::prepare_focus_recovery()
{
    provider_.copy_focus_recovery(focus_recovery_);
    if (!focus_recovery_.required) return;
    state_.show_focus_recovery();
    ESP_LOGW(kTag, "FOCUS_RECOVERY_REQUIRED activityCode=%s checkpointSeconds=%lu",
             focus_recovery_.activity_code,
             static_cast<unsigned long>(focus_recovery_.checkpoint_seconds));
}

void LocalApp::handle_focus_recovery(bool resume, std::int64_t now_us)
{
    if (!focus_recovery_.required || !provider_.resolve_focus_recovery(resume, now_us)) return;
    if (resume && !state_.restore_active_focus(
            focus_recovery_.activity_code, focus_recovery_.checkpoint_seconds, now_us)) {
        ESP_LOGE(kTag, "FOCUS_RECOVERY_RESUME_FAILED activityCode=%s",
                 focus_recovery_.activity_code);
        return;
    }
    focus_recovery_ = {};
    state_.show_home();
    provider_.request_sync(SyncTrigger::kFocusChanged);
    render_full(now_us);
}

void LocalApp::service_battery(std::int64_t now_us)
{
    if (!battery_.service(now_us)) return;
    const auto& value = battery_.snapshot();
    if (value.voltage_valid) {
        std::snprintf(battery_text_, sizeof(battery_text_), "%u%%%s",
                      static_cast<unsigned>(value.estimated_percent),
                      value.charge_state == power::BatteryChargeState::kCharging ? "+" : "");
    } else {
        std::snprintf(battery_text_, sizeof(battery_text_), "--%%");
    }
    if (battery_.consume_low_event()) {
        ESP_LOGW(kTag, "BATTERY_LOW reminder=true mv=%lu",
                 static_cast<unsigned long>(value.battery_millivolts));
    }
    if (battery_.consume_critical_event()) {
        // Focus START/COMPLETE and five-minute checkpoints are already in NVS.
        // Request a final network drain, but do not auto-sleep until the V1.1
        // divider and PGOOD_N path have passed real-hardware validation.
        if (state_.running()) provider_.checkpoint_focus(state_.elapsed_seconds(now_us));
        provider_.request_sync(SyncTrigger::kConnectivityRestored);
        ESP_LOGE(kTag, "BATTERY_CRITICAL safeState=NVS_SAVED autoSleep=false mv=%lu",
                 static_cast<unsigned long>(value.battery_millivolts));
    }
}

DeepSleepPlanInput LocalApp::deep_sleep_plan_input(std::int64_t now_us)
{
    provider_.refresh_clock(now_us);
    provider_.copy_snapshot(render_snapshot_);
    AlarmNow alarm_now{};
    if (parse_alarm_now(render_snapshot_, alarm_now)) {
        state_.configure_alarm_now(alarm_now);
    }

    DeepSleepPlanInput input{};
    input.now_utc = provider_.utc_seconds_at(now_us);
    input.timer_running = state_.timer_running();
    input.timer_paused = state_.timer_paused();
    input.timer_ringing = state_.timer_alarm_active();
    input.timer_remaining_seconds = state_.timer_remaining_seconds(now_us);
    input.timer_duration_minutes = state_.timer_duration_minutes();
    input.deep_sleep_enabled = power::kDeepSleepEnabled;
    input.timer_deep_sleep_enabled = power::kTimerDeepSleepEnabled;
    input.alarm_deep_sleep_enabled = power::kAlarmDeepSleepEnabled;

    AlarmOccurrence next_alarm{};
    if (state_.alarms().next_enabled(state_.alarm_now(), next_alarm)) {
        input.has_future_alarm = true;
        const std::uint32_t minute_seconds =
            static_cast<std::uint32_t>(next_alarm.minutes_until) * 60U;
        const std::uint32_t current_second = input.now_utc > 0
            ? static_cast<std::uint32_t>(input.now_utc % 60LL)
            : 0U;
        input.alarm_seconds_until = minute_seconds > current_second
            ? minute_seconds - current_second
            : 0U;
    }
    return input;
}

void LocalApp::show_deep_sleep_rejection(
    DeepSleepRejectReason reason,
    bool voice_request,
    std::int64_t now_us)
{
    const char* detail = "当前状态不允许休眠";
    switch (reason) {
        case DeepSleepRejectReason::kTimerTooClose:
            detail = "倒计时不足10分钟，暂不休眠";
            break;
        case DeepSleepRejectReason::kTimerRinging:
            detail = "请先停止倒计时响铃";
            break;
        case DeepSleepRejectReason::kAlarmWakeUnverified:
            detail = "存在未验证的闹钟唤醒，暂不休眠";
            break;
        case DeepSleepRejectReason::kAlarmTooClose:
            detail = "闹钟即将响铃，暂不休眠";
            break;
        case DeepSleepRejectReason::kFeatureDisabled:
            detail = "休眠功能暂不可用";
            break;
        case DeepSleepRejectReason::kInvalidClock:
            detail = "时间未就绪，暂不休眠";
            break;
        case DeepSleepRejectReason::kNone:
            break;
    }
    ESP_LOGW(kTag, "DEEP_SLEEP_REJECT reason=%s",
             deep_sleep_reject_reason_name(reason));
#if SPARK_VOICE_ENABLED
    if (voice_request) {
        voice_error_detail_ = detail;
        return;
    }
#else
    (void)voice_request;
#endif
    ui::screens::draw_sleep_blocked(ui_.canvas(), detail);
    present_frame("DEEP_SLEEP_BLOCKED");
    vTaskDelay(pdMS_TO_TICKS(1500));
    render_full(now_us);
}

bool LocalApp::queue_voice_deep_sleep(std::int64_t now_us)
{
    ESP_LOGI(kTag, "DEEP_SLEEP_REQUEST source=VOICE");
    const DeepSleepPlan plan = make_deep_sleep_plan(deep_sleep_plan_input(now_us));
    if (!plan.allowed) {
        show_deep_sleep_rejection(plan.reject_reason, true, now_us);
        return false;
    }
#if SPARK_VOICE_ENABLED
    pending_deep_sleep_ = true;
    voice_command_target_ = VoiceCommandTarget::kDeepSleep;
#endif
    return true;
}

bool LocalApp::enter_deep_sleep_now(
    DeepSleepRequestSource source,
    std::int64_t now_us)
{
    if (source == DeepSleepRequestSource::kRed) {
        ESP_LOGI(kTag, "DEEP_SLEEP_REQUEST source=RED");
    }
    DeepSleepPlanInput input = deep_sleep_plan_input(now_us);
    const DeepSleepPlan plan = make_deep_sleep_plan(input);
    ESP_LOGI(
        kTag,
        "DEEP_SLEEP_PLAN timerRemaining=%lu timerWakeAt=%lld alarmWakeAt=%lld selectedWakeAt=%lld wakeReason=%s",
        static_cast<unsigned long>(input.timer_remaining_seconds),
        static_cast<long long>(plan.timer_wake_utc),
        static_cast<long long>(plan.alarm_wake_utc),
        static_cast<long long>(plan.selected_wake_utc),
        plan.selected_wake_utc == 0 ? "RED_ONLY" :
            (plan.selected_wake_utc == plan.alarm_wake_utc ? "ALARM" : "TIMER"));
    if (!plan.allowed) {
        show_deep_sleep_rejection(
            plan.reject_reason,
            source == DeepSleepRequestSource::kVoice,
            now_us);
        return false;
    }

    const DeepSleepRecord record = make_deep_sleep_record(input, plan);
    if (!deep_sleep_record_valid(record) ||
        !deep_sleep_runtime::set_current_utc_seconds(input.now_utc)) {
        show_deep_sleep_rejection(
            DeepSleepRejectReason::kInvalidClock,
            source == DeepSleepRequestSource::kVoice,
            now_us);
        return false;
    }
    deep_sleep_runtime::save_record(record);
    ESP_LOGI(
        kTag,
        "TIMER_SLEEP_RECORD_SAVE deadline=%lld remaining=%lu rtcBytes=%u",
        static_cast<long long>(record.timer_deadline_utc),
        static_cast<unsigned long>(record.remaining_seconds_at_sleep),
        static_cast<unsigned>(sizeof(DeepSleepRecord)));
    if (!deep_sleep_runtime::configure_wakeup(plan.selected_sleep_seconds)) {
        deep_sleep_runtime::consume_record();
        show_deep_sleep_rejection(
            DeepSleepRejectReason::kFeatureDisabled,
            source == DeepSleepRequestSource::kVoice,
            now_us);
        return false;
    }

    ui::screens::draw_goodbye(ui_.canvas());
    present_frame("GOODBYE");
    vTaskDelay(pdMS_TO_TICKS(1200));

    provider_.set_online(false);
    for (int attempt = 0; provider_.sync_in_progress() && attempt < 100; ++attempt) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
#if SPARK_VOICE_ENABLED
    if (voice_recorder_.active()) voice_recorder_.cancel();
    release_voice_capture_http_reservation("deep_sleep");
    if (voice_playback_.active() && active_playback_generation_ != 0U) {
        voice_playback_.cancel_generation(active_playback_generation_);
    }
    stop_timer_alarm_audio();
    const esp_err_t amp_result = VoiceRecorder::ensure_amp_muted();
#else
    const esp_err_t amp_result = ESP_OK;
#endif
#if SPARK_BLE_PROVISIONING
    const bool wifi_stopped = connectivity::terminal_connectivity().shutdown_for_sleep();
#else
    const bool wifi_stopped = true;
#endif
    const bool lcd_stopped = ui_.enter_sleep();
    ESP_LOGI(
        kTag,
        "DEEP_SLEEP_ENTER timerWakeSeconds=%lu redWake=true wifi=%s lcd=%s amp=%s mic=idle",
        static_cast<unsigned long>(plan.selected_sleep_seconds),
        wifi_stopped ? "stopped" : "error",
        lcd_stopped ? "sleep" : "error",
        esp_err_to_name(amp_result));
    deep_sleep_runtime::enter();
}

void LocalApp::guard_red_wake_release()
{
    if (!deep_sleep_runtime::is_red_wake()) return;
    int stable_release_ms = 0;
    for (int elapsed_ms = 0; elapsed_ms < 5000 && stable_release_ms < 50;
         elapsed_ms += 10) {
        if (buttons_.red_raw_level() == 1) stable_release_ms += 10;
        else stable_release_ms = 0;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    ESP_LOGI(kTag, "DEEP_SLEEP_RED_RELEASE_GUARD released=%s",
             buttons_.red_raw_level() == 1 ? "true" : "false");
}

ui::DemoModel LocalApp::make_ui_model(uint32_t elapsed_seconds, int64_t now_us)
{
    provider_.refresh_clock(now_us);
    provider_.copy_snapshot(render_snapshot_);
    const TerminalSnapshot& snapshot = render_snapshot_;
    if (!focus_recovery_.required && snapshot.source == SnapshotSource::kDeviceApiLive &&
        snapshot.active_focus_available &&
        state_.restore_active_focus(
            snapshot.active_focus_activity_code,
            snapshot.active_focus_elapsed_seconds,
            now_us)) {
        ESP_LOGI(
            kTag,
            "FOCUS_RESTORED sessionId=%llu activityCode=%s elapsedSeconds=%lu",
            static_cast<unsigned long long>(snapshot.active_focus_id),
            snapshot.active_focus_activity_code,
            static_cast<unsigned long>(snapshot.active_focus_elapsed_seconds));
    }
    if (snapshot.source == SnapshotSource::kDeviceApiLive &&
        snapshot.revision != last_focus_reconcile_revision_) {
        last_focus_reconcile_revision_ = snapshot.revision;
        if (snapshot.active_focus_available && state_.running()) {
            reconciled_active_focus_id_ = snapshot.active_focus_id;
            ESP_LOGI(
                kTag,
                "ACTIVE_FOCUS_RECONCILE backendRunning=true localRunning=true sessionId=%llu activityCode=%s elapsedSeconds=%lu",
                static_cast<unsigned long long>(snapshot.active_focus_id),
                snapshot.active_focus_activity_code,
                static_cast<unsigned long>(snapshot.active_focus_elapsed_seconds));
            ESP_LOGI(
                kTag,
                "FOCUS_LOCAL_ACTIVE_SET running=true sessionId=%llu subject=%s activity=%s startedAtMonotonic=%lld",
                static_cast<unsigned long long>(snapshot.active_focus_id),
                state_.selected_subject().name,
                state_.selected_activity().name,
                static_cast<long long>(
                    now_us - static_cast<int64_t>(state_.elapsed_seconds(now_us)) * 1000000LL));
        } else if (!snapshot.active_focus_available && state_.running() &&
                   reconciled_active_focus_id_ != 0U &&
                   state_.clear_active_focus_from_backend()) {
            ESP_LOGI(
                kTag,
                "ACTIVE_FOCUS_RECONCILE backendRunning=false localRunning=false previousSessionId=%llu action=CLEAR_STALE_LOCAL",
                static_cast<unsigned long long>(reconciled_active_focus_id_));
            reconciled_active_focus_id_ = 0U;
            last_home_focus_log_second_ = UINT32_MAX;
        } else if (!snapshot.active_focus_available && !state_.running()) {
            reconciled_active_focus_id_ = 0U;
        }
    }
    state_.configure_schedule(snapshot.schedule_count, snapshot.schedule_current_index);
    for (std::size_t index = 0U; index < kMaximumScheduleItems; ++index) {
        schedule_items_[index] = {
            snapshot.schedule[index].time,
            snapshot.schedule[index].title,
        };
    }
    const std::size_t preview_index = snapshot.schedule_count == 0U
        ? 0U
        : std::min<std::size_t>(snapshot.schedule_current_index, snapshot.schedule_count - 1U);
    const std::size_t next_preview_index = snapshot.schedule_count == 0U
        ? 0U
        : std::min<std::size_t>(preview_index + 1U, snapshot.schedule_count - 1U);
    const auto& activity = state_.selected_activity();

    format_elapsed(elapsed_text_, sizeof(elapsed_text_), elapsed_seconds);

    const uint32_t total_minutes = snapshot.completed_focus_seconds / 60U;
    if (snapshot.statistics_known) {
        std::snprintf(
            total_duration_text_,
            sizeof(total_duration_text_),
            "%lu 小时 %02lu 分",
            static_cast<unsigned long>(total_minutes / 60U),
            static_cast<unsigned long>(total_minutes % 60U));
        std::snprintf(
            completed_count_text_,
            sizeof(completed_count_text_),
            "%lu 次",
            static_cast<unsigned long>(snapshot.completed_count));
    } else {
        std::snprintf(total_duration_text_, sizeof(total_duration_text_), "统计待同步");
        std::snprintf(completed_count_text_, sizeof(completed_count_text_), "--");
    }
    if (snapshot.streak_days_known) {
        std::snprintf(
            streak_days_text_,
            sizeof(streak_days_text_),
            "%lu 天",
            static_cast<unsigned long>(snapshot.streak_days));
    } else {
        streak_days_text_[0] = '\0';
    }
    std::snprintf(
        schedule_range_text_, sizeof(schedule_range_text_), "%s", snapshot.schedule_range);

    const char* data_status = business_data_status(snapshot);

    return {
        {snapshot.date_and_weekday, snapshot.time, battery_text_, battery_.snapshot().low},
        {snapshot.date_and_weekday, snapshot.time, battery_text_, battery_.snapshot().low},
        {snapshot.current_plan_time_range, snapshot.current_plan_title},
        {snapshot.next_plan_time_range, snapshot.next_plan_title},
        {{snapshot.current_plan_time_range, snapshot.current_plan_title},
         activity.focus_label,
         elapsed_text_,
         ui::subject_color_for_order(state_.subject_index())},
        {{snapshot.schedule[preview_index].time, snapshot.schedule[preview_index].title},
         {snapshot.schedule[next_preview_index].time, snapshot.schedule[next_preview_index].title}},
        schedule_range_text_,
        {total_duration_text_, completed_count_text_, streak_days_text_},
        data_status,
    };
}

void LocalApp::render_full(int64_t now_us)
{
    const int64_t render_started_us = esp_timer_get_time();
    if (root_nav_latency_.active) {
        ESP_LOGI(
            kTag,
            "ROOT_NAV_RENDER_START timestamp=%lld",
            static_cast<long long>(render_started_us / 1000LL));
    }
    const auto finish_root_nav_render = [&]() {
        if (!root_nav_latency_.active) return;
        const int64_t render_done_us = esp_timer_get_time();
        const bool overlapped_sync = root_nav_latency_.sync_in_progress ||
            provider_.sync_in_progress();
        ESP_LOGI(
            kTag,
            "ROOT_NAV_RENDER_DONE timestamp=%lld",
            static_cast<long long>(render_done_us / 1000LL));
        ESP_LOGI(
            kTag,
            "ROOT_NAV_LATENCY inputToStateMs=%lld stateToRenderMs=%lld renderMs=%lld totalMs=%lld syncInProgress=%s",
            static_cast<long long>(
                (root_nav_latency_.state_changed_us - root_nav_latency_.input_us) /
                1000LL),
            static_cast<long long>(
                (render_started_us - root_nav_latency_.state_changed_us) / 1000LL),
            static_cast<long long>((render_done_us - render_started_us) / 1000LL),
            static_cast<long long>((render_done_us - root_nav_latency_.input_us) / 1000LL),
            overlapped_sync ? "true" : "false");
        root_nav_latency_.active = false;
    };
    AlarmNow alarm_now{};
    if (parse_alarm_now(render_snapshot_, alarm_now)) {
        state_.configure_alarm_now(alarm_now);
        const AppUpdate cleanup = state_.cleanup_expired_alarms(
            render_snapshot_.business_date,
            alarm_now.hour,
            alarm_now.minute);
        if (cleanup.action == AppAction::kAlarmCleanup) {
            const bool saved = alarm_store_.save(state_.alarms());
            ESP_LOGI(kTag,
                     "EXPIRED_ONE_SHOT_CLEANUP phase=PRE_RENDER remaining=%u nvsSaved=%s",
                     static_cast<unsigned>(state_.alarms().count()),
                     saved ? "true" : "false");
        }
    }
    const uint32_t elapsed = state_.elapsed_seconds(now_us);
    auto model = make_ui_model(elapsed, now_us);
    const bool home_frame = state_.screen() == AppScreen::kHome;
    const bool home_slot_valid =
        render_snapshot_.current_plan_time_range[0] != '\0' &&
        render_snapshot_.current_plan_title[0] != '\0';
    const char* home_task = ui::screens::home_current_slot_text(model.current_plan);
    const bool home_has_task = std::strcmp(home_task, "暂无") != 0;
    if (home_frame) {
        ESP_LOGI(
            kTag,
            "HOME_FRAME_BEGIN revision=%lu plansVersion=%s slotValid=%s hasTask=%s",
            static_cast<unsigned long>(render_snapshot_.revision),
            render_snapshot_.plans_version,
            home_slot_valid ? "true" : "false",
            home_has_task ? "true" : "false");
        if (state_.running()) {
            last_home_focus_log_second_ = elapsed;
            ESP_LOGI(
                kTag,
                "HOME_FOCUS_RENDER active=true subject=%s activity=%s elapsedSeconds=%lu",
                state_.selected_subject().name,
                state_.selected_activity().name,
                static_cast<unsigned long>(elapsed));
        } else {
            last_home_focus_log_second_ = UINT32_MAX;
        }
    }
    const auto draw_voice_page = [&](ui::VoicePageModel voice_model) {
        voice_model.header = model.header;
        ui::screens::draw_voice_page(ui_.canvas(), voice_model);
    };

#if SPARK_BLE_PROVISIONING
    if (device_not_paired_visible_ && is_root_screen(state_.screen())) {
        ui::screens::draw_device_not_paired(ui_.canvas());
        present_frame("DEVICE_NOT_PAIRED");
        finish_root_nav_render();
        ESP_LOGI(kTag, "STATE %s", app_screen_name(state_.screen()));
        return;
    }
#endif

    switch (state_.screen()) {
        case AppScreen::kSplash:
            ui::screens::draw_splash(ui_.canvas());
            break;
        case AppScreen::kHome:
            ui::screens::draw_home(
                ui_.canvas(), model.header, model.current_plan, model.focus,
                state_.running(), model.data_status);
            break;
        case AppScreen::kVoiceHome:
            ui::screens::draw_voice_home(
                ui_.canvas(), model.header, model.data_status);
            break;
        case AppScreen::kSchedule:
            ui::screens::draw_schedule(
                ui_.canvas(),
                model.header,
                schedule_items_.data(),
                render_snapshot_.schedule_count,
                render_snapshot_.schedule_current_index,
                model.data_status);
            break;
        case AppScreen::kScheduleDay: {
            const int maximum_scroll = ui::schedule_max_scroll_px(
                schedule_items_.data(), render_snapshot_.schedule_count);
            const int initial_scroll = ui::schedule_initial_scroll_px(
                schedule_items_.data(),
                render_snapshot_.schedule_count,
                render_snapshot_.schedule_current_index);
            state_.configure_schedule_day_scroll(
                static_cast<std::size_t>(maximum_scroll),
                static_cast<std::size_t>(initial_scroll),
                static_cast<std::size_t>(ui::kScheduleLineHeight));
            ui::screens::draw_schedule_day(
                ui_.canvas(),
                model.header,
                schedule_items_.data(),
                render_snapshot_.schedule_count,
                render_snapshot_.schedule_current_index,
                static_cast<int>(state_.schedule_scroll_px()),
                model.data_status);
            break;
        }
        case AppScreen::kAchievements:
            ui::screens::draw_achievement(ui_.canvas(), model);
            break;
        case AppScreen::kWeeklySummary:
            ui::screens::draw_weekly_summary(
                ui_.canvas(),
                model.header,
                ui::WeeklySummaryModel{
                    render_snapshot_.weekly_stats_available,
                    render_snapshot_.weekly_completed_focus_seconds,
                    render_snapshot_.weekly_completed_count,
                    render_snapshot_.weekly_elapsed_natural_days},
                model.data_status);
            break;
        case AppScreen::kTimer:
            ui::screens::draw_timer_root(
                ui_.canvas(),
                model.header,
                state_.timer_duration_minutes(),
                state_.timer_running(),
                state_.timer_paused(),
                state_.timer_remaining_seconds(now_us));
            last_timer_remaining_second_ = state_.timer_remaining_seconds(now_us);
            break;
        case AppScreen::kTimerSet:
            ui::screens::draw_timer_set(
                ui_.canvas(), model.header, state_.timer_selected_minutes());
            break;
        case AppScreen::kTimerDetail:
            ui::screens::draw_timer_detail(
                ui_.canvas(), model.header, state_.timer_remaining_seconds(now_us));
            last_timer_remaining_second_ = state_.timer_remaining_seconds(now_us);
            break;
        case AppScreen::kTimerCancelConfirm:
            ui::screens::draw_timer_cancel_confirm(
                ui_.canvas(), model.header, state_.timer_remaining_seconds(now_us));
            break;
        case AppScreen::kTimerAlarm:
            ui::screens::draw_timer_alarm(
                ui_.canvas(), model.header, state_.timer_duration_minutes());
            break;
        case AppScreen::kAlarm:
            ui::screens::draw_alarm_root(
                ui_.canvas(), model.header, state_.alarms(), state_.alarm_now());
            {
                AlarmOccurrence next{};
                char next_time[8] = "NONE";
                std::uint32_t next_id = 0U;
                if (state_.alarms().next_enabled(state_.alarm_now(), next)) {
                    const AlarmEntry& entry = state_.alarms().at(next.index);
                    next_id = entry.id;
                    std::snprintf(next_time, sizeof(next_time), "%02u:%02u",
                                  static_cast<unsigned>(entry.hour),
                                  static_cast<unsigned>(entry.minute));
                }
                ESP_LOGI(kTag,
                    "ALARM_ROOT_RENDER count=%u nextAlarmId=%lu nextAlarmTime=%s",
                    static_cast<unsigned>(state_.alarms().count()),
                    static_cast<unsigned long>(next_id), next_time);
            }
            break;
        case AppScreen::kAlarmList:
            ui::screens::draw_alarm_list(
                ui_.canvas(), model.header, state_.alarms(), state_.alarm_now(),
                state_.alarm_list_selected_index());
            break;
        case AppScreen::kAlarmCreate:
            ui::screens::draw_alarm_create(
                ui_.canvas(), model.header, state_.alarm_draft(),
                state_.alarm_editor_field());
            break;
        case AppScreen::kAlarmEdit:
            ui::screens::draw_alarm_edit(
                ui_.canvas(), model.header, state_.alarm_draft(),
                state_.alarm_editor_field(), state_.alarm_editor_value_field());
            break;
        case AppScreen::kAlarmDeleteConfirm:
            ui::screens::draw_alarm_delete_confirm(
                ui_.canvas(), model.header, state_.alarm_draft());
            break;
        case AppScreen::kAlarmRinging:
            ui::screens::draw_alarm_ringing(
                ui_.canvas(), model.header,
                state_.alarms().at(state_.ringing_alarm_index()));
            break;
        case AppScreen::kSystemStatus:
            ui::screens::draw_system_settings(
                ui_.canvas(), model.header, state_.system_settings_index());
            break;
        case AppScreen::kVolumeSetting:
            ui::screens::draw_volume_setting(
                ui_.canvas(), model.header, state_.voice_volume_percent());
            break;
        case AppScreen::kBrightnessSetting:
            ui::screens::draw_brightness_setting(
                ui_.canvas(), model.header, state_.brightness_percent());
            break;
        case AppScreen::kWifiSettings:
#if SPARK_BLE_PROVISIONING
            if (!wifi_scan_started_) {
                wifi_scan_started_ = connectivity::terminal_connectivity().start_wifi_scan();
            }
            wifi_ui_snapshot_ = connectivity::terminal_connectivity().wifi_ui_snapshot();
            {
                std::size_t count = 0U;
                for (; count < wifi_ui_snapshot_.network_count &&
                       count + 1U < wifi_ui_items_.size(); ++count) {
                    std::snprintf(
                        wifi_ui_ssids_[count].data(), wifi_ui_ssids_[count].size(), "%s",
                        wifi_ui_snapshot_.networks[count].ssid);
                    wifi_ui_items_[count] = {
                        wifi_ui_ssids_[count].data(),
                        wifi_ui_snapshot_.networks[count].saved,
                        wifi_ui_snapshot_.networks[count].connected};
                }
                std::snprintf(
                    wifi_ui_ssids_[count].data(), wifi_ui_ssids_[count].size(), "添加新网络");
                wifi_ui_items_[count] = {wifi_ui_ssids_[count].data(), false, false};
                ++count;
                state_.configure_wifi_entry_count(count);
                if (wifi_ui_snapshot_.scanning) {
                    std::snprintf(wifi_status_text_, sizeof(wifi_status_text_), "扫描中");
                } else if (wifi_ui_snapshot_.connected) {
                    const char* quality = wifi_ui_snapshot_.rssi >= -60
                        ? "信号良好" : (wifi_ui_snapshot_.rssi >= -75 ? "信号中等" : "信号较弱");
                    std::snprintf(wifi_status_text_, sizeof(wifi_status_text_), "已连接 · %s", quality);
                } else {
                    std::snprintf(wifi_status_text_, sizeof(wifi_status_text_), "未连接");
                }
                ui::screens::draw_wifi_settings(
                    ui_.canvas(), model.header, wifi_ui_items_.data(), count,
                    state_.wifi_entry_index(), wifi_status_text_);
            }
#else
            ui::screens::draw_wifi_settings(
                ui_.canvas(), model.header, nullptr, 0U, 0U, "未启用");
#endif
            break;
        case AppScreen::kDeviceInfo:
#if SPARK_BLE_PROVISIONING
            wifi_ui_snapshot_ = connectivity::terminal_connectivity().wifi_ui_snapshot();
            ui::screens::draw_device_info(
                ui_.canvas(), model.header,
                {"0.1.1",
                 wifi_ui_snapshot_.current_ssid,
                 wifi_ui_snapshot_.connected ? "已连接" : "未连接",
                 render_snapshot_.transport_online ? "在线" : "离线",
                 wifi_ui_snapshot_.ip,
                 render_snapshot_.sync_failure == SyncFailure::kNone ? "正常" : "异常"});
#else
            ui::screens::draw_device_info(
                ui_.canvas(), model.header,
                {"0.1.1", "--", "未连接", "离线", "--", "异常"});
#endif
            break;
        case AppScreen::kSubjectMenu:
            ui::screens::draw_subject_menu(
                ui_.canvas(),
                model.header,
                subject_items_.data(),
                data::subject_count(),
                state_.subject_index());
            break;
        case AppScreen::kActivityMenu: {
            const auto& subject = state_.selected_subject();
            for (std::size_t index = 0; index < subject.activity_count; ++index) {
                activity_items_[index] = {
                    subject.activities[index].name,
                    ui::subject_color_for_order(state_.subject_index()),
                };
            }
            ui::screens::draw_activity_menu(
                ui_.canvas(),
                model.header,
                subject.name,
                activity_items_.data(),
                subject.activity_count,
                state_.activity_index());
            break;
        }
        case AppScreen::kReadyToStart:
            ui::screens::draw_ready_to_start(
                ui_.canvas(),
                model.header,
                state_.selected_activity().focus_label,
                ui::subject_color_for_order(state_.subject_index()));
            break;
        case AppScreen::kRunning:
            ui::screens::draw_running(ui_.canvas(), model);
            last_timer_second_ = elapsed;
            break;
        case AppScreen::kCompleteConfirm:
            ui::screens::draw_complete_confirm(ui_.canvas(), model);
            break;
        case AppScreen::kCompleteFeedback:
            ui::screens::draw_completion_feedback(
                ui_.canvas(), model, state_.feedback_elapsed_ms(now_us));
            last_feedback_frame_us_ = now_us;
            break;
        case AppScreen::kFocusRecovery:
            format_elapsed(recovery_elapsed_text_, sizeof(recovery_elapsed_text_),
                           focus_recovery_.checkpoint_seconds);
            ui::screens::draw_focus_recovery(
                ui_.canvas(), focus_label_for_code(focus_recovery_.activity_code),
                recovery_elapsed_text_);
            break;
        case AppScreen::kListening:
#if SPARK_VOICE_ENABLED
            format_voice_elapsed(
                voice_elapsed_text_, sizeof(voice_elapsed_text_), voice_recorder_.elapsed_ms());
            draw_voice_page(
                {ui::VoiceState::kListening,
                 nullptr,
                 0U,
                 static_cast<uint32_t>(std::max<int64_t>(
                     0, now_us - voice_listening_started_us_) / 1000LL),
                 voice_elapsed_text_,
                 nullptr,
                 nullptr,
                 smoothed_voice_level_});
            last_voice_second_ = voice_recorder_.elapsed_ms() / 1000U;
#else
            draw_voice_page({ui::VoiceState::kLocalOnly, nullptr, 0U, 0U});
#endif
            break;
        case AppScreen::kVoiceSending:
#if SPARK_VOICE_ENABLED
            draw_voice_page(
                {ui::VoiceState::kProcessing,
                 nullptr,
                 0U,
                 static_cast<uint32_t>(std::max<int64_t>(
                     0, now_us - voice_sending_started_us_) / 1000LL)});
            last_voice_animation_frame_us_ = now_us;
#else
            draw_voice_page({ui::VoiceState::kLocalOnly, nullptr, 0U, 0U});
#endif
            break;
        case AppScreen::kVoiceResult:
#if SPARK_VOICE_ENABLED
            draw_voice_page(
                make_voice_response_page(ui::VoiceState::kResult, now_us));
#else
            draw_voice_page({ui::VoiceState::kLocalOnly, nullptr, 0U, 0U});
#endif
            break;
        case AppScreen::kVoiceSpeaking:
#if SPARK_VOICE_ENABLED
            draw_voice_page(
                make_voice_response_page(ui::VoiceState::kSpeaking, now_us));
            last_voice_animation_frame_us_ = now_us;
#else
            draw_voice_page({ui::VoiceState::kLocalOnly, nullptr, 0U, 0U});
#endif
            break;
        case AppScreen::kVoiceError:
            draw_voice_page(
                {state_.voice_quota_exhausted()
                     ? ui::VoiceState::kFreeQuotaExhausted
                     : ui::VoiceState::kCaptureError,
                 nullptr,
                 0U,
                 0U,
                 nullptr,
                 voice_error_detail_,
                 nullptr});
            break;
        case AppScreen::kVoiceOverlay:
            draw_voice_page({ui::VoiceState::kLocalOnly, nullptr, 0U, 0U});
            break;
    }

    if (home_frame) {
        ESP_LOGI(
            kTag,
            "HOME_FRAME_END revision=%lu slotValid=%s taskTextBytes=%u",
            static_cast<unsigned long>(render_snapshot_.revision),
            home_slot_valid ? "true" : "false",
            static_cast<unsigned>(std::strlen(home_task)));
    }
    const bool present_ok = !home_frame || home_slot_valid
        ? present_frame(home_frame ? "HOME" : "FULL_RENDER")
        : true;
    if (home_frame) {
        ESP_LOGI(
            kTag,
            "HOME_PRESENT revision=%lu completeFrame=%s",
            static_cast<unsigned long>(render_snapshot_.revision),
            home_slot_valid && present_ok ? "true" : "false");
    }
    finish_root_nav_render();
    if (state_.screen() == AppScreen::kVoiceResult) {
        const std::size_t first = state_.voice_response_top_line();
        const std::size_t line_count = state_.voice_response_line_count();
        const std::size_t last = line_count == 0U
            ? 0U
            : std::min(
                  line_count - 1U,
                  first + ui::screens::kVoiceResponseVisibleLineCount - 1U);
        ESP_LOGI(
            kTag,
            "VOICE_RESULT_REDRAW topLine=%u firstVisibleLine=%u lastVisibleLine=%u mode=FULL_PAGE",
            static_cast<unsigned>(first),
            static_cast<unsigned>(first),
            static_cast<unsigned>(last));
    }
    ESP_LOGI(kTag, "STATE %s", app_screen_name(state_.screen()));
}

void LocalApp::render_header(int64_t now_us)
{
#if SPARK_BLE_PROVISIONING
    if (device_not_paired_visible_) return;
#endif
    if (state_.screen() == AppScreen::kSplash) {
        return;
    }
    if (state_.screen() == AppScreen::kHome) {
        render_full(now_us);
        return;
    }
    const auto model = make_ui_model(state_.elapsed_seconds(now_us), now_us);
    ui::screens::draw_header(ui_.canvas(), model.header);
    present_region(ui::screens::kHeaderRect, "HEADER_CLOCK");
}

void LocalApp::service_periodic_sync(int64_t now_us)
{
    const bool page_eligible =
        state_.screen() == AppScreen::kHome ||
        state_.screen() == AppScreen::kSchedule ||
        state_.screen() == AppScreen::kScheduleDay ||
        state_.screen() == AppScreen::kAchievements ||
        state_.screen() == AppScreen::kWeeklySummary;
    if (!page_eligible || now_us - last_dashboard_poll_us_ < kDashboardPollIntervalUs) {
        return;
    }
    provider_.copy_snapshot(render_snapshot_);
    if (!render_snapshot_.transport_online) return;
    if (provider_.sync_in_progress()) return;
    last_dashboard_poll_us_ = now_us;
    provider_.request_sync(SyncTrigger::kPeriodic);
}

#if SPARK_VOICE_ENABLED
void LocalApp::clear_voice_response_text()
{
    if (voice_response_text_ != nullptr) {
        heap_caps_free(voice_response_text_);
        voice_response_text_ = nullptr;
    }
    voice_response_received_bytes_ = 0U;
    voice_response_stored_bytes_ = 0U;
    voice_response_codepoints_ = 0U;
    voice_response_truncated_ = false;
    voice_text_visibility_.reset(0U, 0U);
    voice_text_progress_checkpoint_ = 25U;
}

bool LocalApp::copy_voice_response_text(const char* text)
{
    if (text == nullptr) return false;
    const std::size_t bytes = std::strlen(text);
    if (bytes > network::kVoiceResponseTextMaximumBytes) return false;
    auto* copy = static_cast<char*>(heap_caps_malloc(
        bytes + 1U, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (copy == nullptr) return false;
    std::memcpy(copy, text, bytes + 1U);
    clear_voice_response_text();
    voice_response_text_ = copy;
    voice_response_received_bytes_ = bytes;
    voice_response_stored_bytes_ = bytes;
    voice_response_codepoints_ = ui::count_utf8_codepoints(text);
    voice_text_visibility_.reset(bytes, voice_response_codepoints_);
    return true;
}

void LocalApp::log_voice_text_layout() const
{
    const std::size_t visual_lines = ui::count_visual_lines(
        voice_response_text_ != nullptr ? voice_response_text_ : "",
        voice_response_codepoints_,
        ui::screens::kVoiceResponseTextWidth,
        ui::screens::kVoiceResponseTextSize);
    const std::size_t max_scroll = ui::text_viewport_max_scroll(
        visual_lines, ui::screens::kVoiceResponseVisibleLineCount);
    ESP_LOGI(
        kTag,
        "VOICE_TEXT_LAYOUT bytes=%u codepoints=%u visualLines=%u visibleLines=%u maxScroll=%u",
        static_cast<unsigned>(voice_response_stored_bytes_),
        static_cast<unsigned>(voice_response_codepoints_),
        static_cast<unsigned>(visual_lines),
        static_cast<unsigned>(ui::screens::kVoiceResponseVisibleLineCount),
        static_cast<unsigned>(max_scroll));
}

void LocalApp::update_voice_text_progress(int64_t now_us)
{
    if (voice_playback_duration_ms_ == 0U) return;
    const std::uint32_t elapsed_ms = static_cast<std::uint32_t>(
        std::max<std::int64_t>(0, now_us - voice_speaking_started_us_) / 1000LL);
    voice_text_visibility_.visible_codepoints = ui::playback_visible_codepoints(
        voice_text_visibility_.full_codepoints,
        elapsed_ms,
        voice_playback_duration_ms_);
    voice_text_visibility_.visible_bytes = ui::utf8_prefix_bytes(
        voice_response_text_, voice_text_visibility_.visible_codepoints);

    const std::uint32_t audio_percent = std::min<std::uint32_t>(
        100U,
        static_cast<std::uint32_t>(
            (static_cast<std::uint64_t>(elapsed_ms) * 100U) /
            voice_playback_duration_ms_));
    while (voice_text_progress_checkpoint_ <= 75U &&
           audio_percent >= voice_text_progress_checkpoint_) {
        ESP_LOGI(
            kTag,
            "VOICE_TEXT_PROGRESS audioPercent=%u visibleBytes=%u fullBytes=%u",
            static_cast<unsigned>(voice_text_progress_checkpoint_),
            static_cast<unsigned>(voice_text_visibility_.visible_bytes),
            static_cast<unsigned>(voice_text_visibility_.full_bytes));
        voice_text_progress_checkpoint_ = static_cast<std::uint8_t>(
            voice_text_progress_checkpoint_ + 25U);
    }
}

void LocalApp::force_complete_voice_text()
{
    const std::size_t before = voice_text_visibility_.visible_bytes;
    voice_text_visibility_.force_complete();
    voice_text_progress_checkpoint_ = 100U;
    ESP_LOGI(
        kTag,
        "VOICE_TEXT_FORCE_COMPLETE beforeVisibleBytes=%u fullBytes=%u afterVisibleBytes=%u",
        static_cast<unsigned>(before),
        static_cast<unsigned>(voice_text_visibility_.full_bytes),
        static_cast<unsigned>(voice_text_visibility_.visible_bytes));
}

void LocalApp::enter_voice_result(int64_t now_us)
{
    // Result is a full-text reading mode. Complete visibility before changing
    // screen state so it never depends on a final animation tick.
    force_complete_voice_text();
    const char* const text = voice_response_text_ != nullptr ? voice_response_text_ : "";
    const std::size_t visual_lines = ui::count_visual_lines(
        text,
        voice_response_codepoints_,
        ui::screens::kVoiceResponseTextWidth,
        ui::screens::kVoiceResponseTextSize);
    ESP_LOGI(
        kTag,
        "VOICE_FULL_TEXT_STATE responseBytes=%u responseCodepoints=%u visibleBytes=%u layoutCodepoints=%u",
        static_cast<unsigned>(voice_response_stored_bytes_),
        static_cast<unsigned>(voice_response_codepoints_),
        static_cast<unsigned>(voice_text_visibility_.visible_bytes),
        static_cast<unsigned>(voice_text_visibility_.visible_codepoints));
    state_.show_voice_result(
        now_us, visual_lines, ui::screens::kVoiceResponseVisibleLineCount);
    ESP_LOGI(
        kTag,
        "VOICE_RESULT_ENTER state=%s responseBytes=%u visibleBytes=%u codepoints=%u visualLines=%u visibleLines=%u maxScroll=%u topLine=%u",
        app_screen_name(state_.screen()),
        static_cast<unsigned>(voice_text_visibility_.full_bytes),
        static_cast<unsigned>(voice_text_visibility_.visible_bytes),
        static_cast<unsigned>(voice_response_codepoints_),
        static_cast<unsigned>(visual_lines),
        static_cast<unsigned>(ui::screens::kVoiceResponseVisibleLineCount),
        static_cast<unsigned>(state_.voice_response_max_scroll()),
        static_cast<unsigned>(state_.voice_response_top_line()));
}

ui::VoicePageModel LocalApp::make_voice_response_page(
    ui::VoiceState voice_state,
    int64_t now_us)
{
    const char* const response_text =
        voice_response_text_ != nullptr ? voice_response_text_ : "";
    const uint32_t elapsed_ms = voice_state == ui::VoiceState::kSpeaking
        ? static_cast<uint32_t>(std::max<int64_t>(
              0, now_us - voice_speaking_started_us_) / 1000LL)
        : voice_playback_duration_ms_;
    if (voice_state == ui::VoiceState::kSpeaking) {
        update_voice_text_progress(now_us);
    }
    const std::size_t visible_codepoints =
        voice_text_visibility_.visible_codepoints;
    const std::size_t line_count = ui::count_visual_lines(
        response_text,
        visible_codepoints,
        ui::screens::kVoiceResponseTextWidth,
        ui::screens::kVoiceResponseTextSize);
    state_.update_voice_response_layout(
        line_count, ui::screens::kVoiceResponseVisibleLineCount);

    ui::VoicePageModel model{};
    model.state = voice_state;
    model.response_text = response_text;
    model.visible_codepoints = visible_codepoints;
    model.animation_ms = elapsed_ms;
    model.response_top_line = state_.voice_response_top_line();
    return model;
}

void LocalApp::start_voice_recording(int64_t now_us)
{
    ESP_LOGI(kTag, "VOICE_STATE VOICE_HOME -> LISTENING");
    if (!voice_worker_ready_) {
        ESP_LOGE(kTag, "VOICE_NO_MEMORY HTTP worker unavailable");
        fail_voice_request(network::VoiceRequestError::kNoMemory, now_us);
        return;
    }
    const bool pending_pcm = voice_worker_.has_pending_pcm();
    const bool playback_active = voice_playback_.active();
    const bool http_busy = !pending_pcm && !playback_active &&
        !voice_capture_http_reservation_ &&
        !voice_capture_http_reservation_.try_acquire();
    if (pending_pcm || playback_active || http_busy) {
        if (!voice_record_start_pending_) {
            voice_record_start_requested_us_ = now_us;
        }
        voice_record_start_pending_ = true;
        state_.cancel_voice();
        ESP_LOGI(
            kTag,
            "VOICE_RECORD_DEFERRED pendingPcm=%s playbackActive=%s httpBusy=%s state=VOICE_HOME",
            pending_pcm ? "true" : "false",
            playback_active ? "true" : "false",
            http_busy ? "true" : "false");
        return;
    }
    ESP_LOGI(kTag, "VOICE_HTTP_GATE_ACQUIRED owner=I2S_RX");
    voice_record_start_pending_ = false;
    voice_record_start_requested_us_ = 0;
    log_voice_heap_state("before_record_task_create");
    const esp_err_t start_error = voice_recorder_.start();
    log_voice_heap_state(start_error == ESP_OK
        ? "after_record_task_create" : "record_task_create_failed");
    if (start_error != ESP_OK) {
        fail_voice_recording(
            voice_recorder_.last_error(), voice_recorder_.last_esp_error(), now_us);
        return;
    }

    voice_summary_ = {};
    clear_voice_response_text();
    voice_error_detail_ = "NETWORK";
    last_voice_second_ = UINT32_MAX;
    smoothed_voice_level_ = 0U;
    voice_listening_started_us_ = now_us;
    voice_sending_started_us_ = 0;
    voice_speaking_started_us_ = 0;
    voice_playback_duration_ms_ = 0U;
    voice_command_target_ = VoiceCommandTarget::kNone;
    last_voice_animation_frame_us_ = 0;
    ESP_LOGI(
        kTag,
        "VOICE_RECORD_START sampleRate=%lu maxDurationMs=%lu psramBytes=%u AMP_SD=LOW",
        static_cast<unsigned long>(VoiceRecorder::kSampleRate),
        static_cast<unsigned long>(VoiceRecorder::kMaxDurationMs),
        static_cast<unsigned>(VoiceRecorder::kBufferBytes));
    ESP_LOGI(
        kTag,
        "VOICE_CAPTURE_TASK stackBytes=%lu priority=%u uiFrameMs=%lld",
        static_cast<unsigned long>(VoiceRecorder::kCaptureTaskStackBytes),
        static_cast<unsigned>(VoiceRecorder::kCaptureTaskPriority),
        static_cast<long long>(kListeningFrameIntervalUs / 1000LL));
}

void LocalApp::submit_voice_recording(bool max_duration, int64_t now_us)
{
    if (max_duration) {
        ESP_LOGI(kTag, "VOICE_RECORD_MAX_DURATION");
    } else {
        ESP_LOGI(kTag, "VOICE_RECORD_SUBMIT");
    }

    VoicePcmBuffer pcm{};
    const esp_err_t submit_error = voice_recorder_.submit(&voice_summary_, &pcm);
    if (submit_error != ESP_OK) {
        fail_voice_recording(
            voice_recorder_.last_error(), voice_recorder_.last_esp_error(), now_us);
        return;
    }
    release_voice_capture_http_reservation("after_i2s_rx_release");

    ESP_LOGI(
        kTag,
        "duration_ms=%lu bytes=%u rms=%lu peak=%lu",
        static_cast<unsigned long>(voice_summary_.duration_ms),
        static_cast<unsigned>(voice_summary_.bytes),
        static_cast<unsigned long>(voice_summary_.rms),
        static_cast<unsigned long>(voice_summary_.peak));
    const std::size_t expected_bytes = expected_pcm_bytes(voice_summary_.duration_ms);
    ESP_LOGI(
        kTag,
        "VOICE_PCM_COVERAGE recordedBytes=%u expectedBytes=%u coveragePercent=%lu",
        static_cast<unsigned>(voice_summary_.bytes),
        static_cast<unsigned>(expected_bytes),
        static_cast<unsigned long>(
            pcm_coverage_percent(voice_summary_.bytes, expected_bytes)));
    ESP_LOGI(kTag, "VOICE_PCM_HANDOFF bytes=%u", static_cast<unsigned>(pcm.bytes));

    ++voice_generation_counter_;
    if (voice_generation_counter_ == 0U) ++voice_generation_counter_;
    active_voice_generation_ = voice_generation_counter_;
    state_.show_voice_sending();
    voice_sending_started_us_ = now_us;
    last_voice_animation_frame_us_ = 0;
    if (!voice_worker_.submit(&pcm, voice_summary_, active_voice_generation_)) {
        network::VoiceRequestWorker::release_pcm(&pcm);
        active_voice_generation_ = 0U;
        fail_voice_request(network::VoiceRequestError::kNoMemory, now_us);
        return;
    }
    ESP_LOGI(kTag, "VOICE_STATE LISTENING -> VOICE_SENDING");
}

void LocalApp::cancel_voice_recording(int64_t now_us)
{
    ESP_LOGI(kTag, "VOICE_RECORD_CANCEL");
    const esp_err_t cancel_error = voice_recorder_.cancel();
    if (cancel_error != ESP_OK) {
        fail_voice_recording(
            voice_recorder_.last_error(), voice_recorder_.last_esp_error(), now_us);
        return;
    }
    release_voice_capture_http_reservation("after_record_cancel");
    ESP_LOGI(kTag, "VOICE_STATE LISTENING -> VOICE_HOME");
    voice_listening_started_us_ = 0;
    last_voice_animation_frame_us_ = 0;
    state_.cancel_voice();
}

void LocalApp::cancel_voice_sending(int64_t)
{
    const uint32_t cancelled_generation = active_voice_generation_;
    active_voice_generation_ = 0U;
    voice_worker_.cancel_generation(cancelled_generation);
    VoiceRecorder::ensure_amp_muted();
    ESP_LOGI(
        kTag,
        "VOICE_SEND_CANCEL_LOCAL generation=%lu backendCancel=deferred",
        static_cast<unsigned long>(cancelled_generation));
    ESP_LOGI(kTag, "VOICE_STATE VOICE_SENDING -> VOICE_HOME");
    voice_sending_started_us_ = 0;
    last_voice_animation_frame_us_ = 0;
    state_.cancel_voice_sending();
}

void LocalApp::cancel_voice_playback(int64_t now_us)
{
    const std::uint32_t generation = active_playback_generation_;
    active_playback_generation_ = 0U;
    voice_playback_.cancel_generation(generation);
    voice_worker_.cancel_active_response(active_response_id_);
    ESP_LOGI(
        kTag,
        "VOICE_PLAYBACK_CANCEL_LOCAL generation=%lu backendCancel=queued AMP_SD=LOW",
        static_cast<unsigned long>(generation));
    active_response_id_[0] = '\0';
    voice_speaking_started_us_ = 0;
    last_voice_animation_frame_us_ = 0;
    state_.cancel_voice_playback();
    if (voice_command_target_ != VoiceCommandTarget::kNone) {
        finish_voice_device_command(now_us);
    }
}

void LocalApp::fail_voice_recording(
    VoiceCaptureError error,
    esp_err_t esp_error,
    int64_t now_us)
{
    const esp_err_t cleanup_error = voice_recorder_.cancel();
    release_voice_capture_http_reservation("after_record_error_cleanup");
    voice_error_detail_ = "MIC";
    ESP_LOGE(
        kTag,
        "VOICE_RECORD_ERROR reason=%s esp=%s cleanup=%s AMP_SD=LOW",
        VoiceRecorder::error_name(error),
        esp_err_to_name(esp_error),
        esp_err_to_name(cleanup_error));
    ESP_LOGI(kTag, "VOICE_STATE LISTENING -> VOICE_ERROR");
    voice_listening_started_us_ = 0;
    voice_sending_started_us_ = 0;
    last_voice_animation_frame_us_ = 0;
    state_.show_voice_error(now_us);
}

void LocalApp::fail_voice_request(network::VoiceRequestError error, int64_t now_us)
{
    const AppScreen previous_screen = state_.screen();
    const esp_err_t cleanup_error = voice_recorder_.cancel();
    release_voice_capture_http_reservation("after_request_error_cleanup");
    const esp_err_t mute_error = VoiceRecorder::ensure_amp_muted();
    voice_error_detail_ = network::VoiceRequestWorker::error_ui_detail(error);
    ESP_LOGE(
        kTag,
        "%s cleanup=%s mute=%s AMP_SD=LOW",
        network::VoiceRequestWorker::error_log_name(error),
        esp_err_to_name(cleanup_error),
        esp_err_to_name(mute_error));
    ESP_LOGI(
        kTag,
        "VOICE_STATE %s -> %s",
        app_screen_name(previous_screen),
        error == network::VoiceRequestError::kFreeQuotaExhausted
            ? "FREE_QUOTA_EXHAUSTED" : "VOICE_ERROR");
    voice_listening_started_us_ = 0;
    voice_sending_started_us_ = 0;
    last_voice_animation_frame_us_ = 0;
    if (error == network::VoiceRequestError::kFreeQuotaExhausted) {
        state_.show_voice_quota_exhausted();
    } else {
        state_.show_voice_error(now_us);
    }
}

void LocalApp::service_voice_recording(int64_t now_us)
{
    if (state_.screen() != AppScreen::kListening || !voice_recorder_.active()) {
        return;
    }

    const VoiceCaptureStep step = voice_recorder_.capture_step();
    if (step == VoiceCaptureStep::kMaxDuration) {
        submit_voice_recording(true, now_us);
        render_full(esp_timer_get_time());
        return;
    }
    if (step == VoiceCaptureStep::kError) {
        const VoiceCaptureError error = voice_recorder_.last_error();
        const esp_err_t esp_error = voice_recorder_.last_esp_error();
        fail_voice_recording(error, esp_error, now_us);
        render_full(esp_timer_get_time());
        return;
    }
    render_voice_activity(now_us);
}

void LocalApp::service_voice_worker(int64_t now_us)
{
    network::VoiceWorkerResult result{};
    while (voice_worker_.poll(&result)) {
        if (result.generation != active_voice_generation_ ||
            state_.screen() != AppScreen::kVoiceSending) {
            ESP_LOGW(
                kTag,
                "VOICE_RESPONSE_STALE generation=%lu active=%lu state=%s",
                static_cast<unsigned long>(result.generation),
                static_cast<unsigned long>(active_voice_generation_),
                app_screen_name(state_.screen()));
            network::VoiceRequestWorker::release_result(&result);
            continue;
        }
        voice_sending_started_us_ = 0;
        last_voice_animation_frame_us_ = 0;
        if (!result.success) {
            active_voice_generation_ = 0U;
            network::VoiceRequestWorker::release_result(&result);
            fail_voice_request(result.error, now_us);
            render_full(esp_timer_get_time());
            continue;
        }
        clear_voice_response_text();
        voice_response_text_ = result.text;
        result.text = nullptr;
        voice_response_received_bytes_ = result.text_received_bytes;
        voice_response_stored_bytes_ = result.text_stored_bytes;
        voice_response_codepoints_ = result.text_codepoints;
        voice_response_truncated_ = result.text_truncated;
        voice_text_visibility_.reset(
            voice_response_stored_bytes_, voice_response_codepoints_);
        voice_text_progress_checkpoint_ = 25U;
        ESP_LOGI(
            kTag,
            "VOICE_RESPONSE_RECEIVED bytes=%u codepoints=%u",
            static_cast<unsigned>(voice_response_stored_bytes_),
            static_cast<unsigned>(voice_response_codepoints_));
        if (result.device_command.type != network::VoiceDeviceCommandType::kNone &&
            !execute_voice_device_command(result.device_command, now_us)) {
            ESP_LOGE(kTag, "VOICE_DEVICE_COMMAND_APPLY result=REJECTED");
            active_voice_generation_ = 0U;
            network::VoiceRequestWorker::release_result(&result);
            clear_voice_response_text();
            // A device command can provide a precise user-facing reason (for
            // example, an empty AlarmStore). Keep that detail instead of
            // replacing it with the generic COMMAND label.
            if (voice_error_detail_ == nullptr ||
                std::strcmp(voice_error_detail_, "NETWORK") == 0) {
                voice_error_detail_ = "COMMAND";
            }
            state_.show_voice_error(now_us);
            render_full(esp_timer_get_time());
            continue;
        }
        // A voice turn may have committed set_schedule_slot. Refresh the
        // shared Backend dashboard immediately; the fingerprint still avoids
        // an LCD redraw when the turn was read-only.
        provider_.request_sync(SyncTrigger::kVoiceCompleted);
        log_voice_text_layout();
        std::snprintf(
            active_response_id_,
            sizeof(active_response_id_),
            "%s",
            result.response_id);
        ESP_LOGI(
            kTag,
            "VOICE_STATE VOICE_SENDING -> %s session=%s sequence=%llu utterance=%s",
            result.audio.samples != nullptr ? "VOICE_SPEAKING" : "VOICE_RESULT",
            result.session_id,
            static_cast<unsigned long long>(result.sequence),
            result.utterance_id);
        if (result.audio.samples != nullptr) {
            active_playback_generation_ = result.generation;
            voice_playback_duration_ms_ = static_cast<uint32_t>(
                (static_cast<uint64_t>(result.audio.bytes) * 1000U) /
                (static_cast<uint64_t>(result.audio.sample_rate) *
                 sizeof(std::int16_t)));
            log_voice_heap_state("before_playback_worker_create");
            const bool playback_submitted =
                voice_playback_.submit(&result.audio, active_playback_generation_);
            log_voice_heap_state(playback_submitted
                ? "after_playback_worker_create" : "playback_worker_create_failed");
            if (!playback_submitted) {
                ESP_LOGE(kTag, "VOICE_NO_MEMORY playback worker on-demand create failed");
                network::VoiceRequestWorker::release_result(&result);
                active_voice_generation_ = 0U;
                active_playback_generation_ = 0U;
                voice_error_detail_ = "SPEAKER";
                state_.show_voice_error(now_us);
                render_full(esp_timer_get_time());
                continue;
            }
            active_voice_generation_ = 0U;
            voice_speaking_started_us_ = now_us;
            state_.show_voice_speaking();
        } else {
            active_voice_generation_ = 0U;
            if (voice_command_target_ != VoiceCommandTarget::kNone) {
                finish_voice_device_command(now_us);
            } else {
                enter_voice_result(now_us);
            }
        }
        network::VoiceRequestWorker::release_result(&result);
        render_full(esp_timer_get_time());
    }
}

void LocalApp::service_voice_playback(int64_t now_us)
{
    VoicePlaybackResult result{};
    while (voice_playback_.poll(&result)) {
        if (result.generation != active_playback_generation_) continue;
        active_playback_generation_ = 0U;
        voice_speaking_started_us_ = 0;
        last_voice_animation_frame_us_ = 0;
        if (result.cancelled || state_.screen() != AppScreen::kVoiceSpeaking) {
            if (voice_command_target_ != VoiceCommandTarget::kNone) {
                finish_voice_device_command(now_us);
                render_full(esp_timer_get_time());
            }
            continue;
        }
        if (!result.success) {
            voice_error_detail_ = "SPEAKER";
            ESP_LOGE(kTag, "VOICE_PLAYBACK_ERROR esp=%s", esp_err_to_name(result.error));
            state_.show_voice_error(now_us);
        } else {
            ESP_LOGI(kTag, "VOICE_STATE VOICE_SPEAKING -> VOICE_RESULT");
            ESP_LOGI(
                kTag,
                "VOICE_PLAYBACK_DONE visibleBytes=%u fullBytes=%u",
                static_cast<unsigned>(voice_text_visibility_.visible_bytes),
                static_cast<unsigned>(voice_text_visibility_.full_bytes));
            if (voice_command_target_ != VoiceCommandTarget::kNone) {
                finish_voice_device_command(now_us);
            } else {
                enter_voice_result(now_us);
            }
        }
        render_full(esp_timer_get_time());
    }
}

void LocalApp::service_deferred_voice_start(int64_t now_us)
{
    if (!voice_record_start_pending_) return;
    if (state_.screen() != AppScreen::kVoiceHome) {
        ESP_LOGI(
            kTag,
            "VOICE_RECORD_DEFERRED_CANCEL state=%s",
            app_screen_name(state_.screen()));
        voice_record_start_pending_ = false;
        voice_record_start_requested_us_ = 0;
        return;
    }
    if (voice_worker_.has_pending_pcm() || voice_playback_.active()) return;
    if (!voice_capture_http_reservation_ &&
        !voice_capture_http_reservation_.try_acquire()) return;

    const int64_t requested_us = voice_record_start_requested_us_;
    voice_record_start_pending_ = false;
    voice_record_start_requested_us_ = 0;
    ESP_LOGI(
        kTag,
        "VOICE_RECORD_DEFERRED_READY waitMs=%lld",
        static_cast<long long>(std::max<int64_t>(0, now_us - requested_us) / 1000LL));
    apply_update(state_.on_ec11_click(now_us), now_us);
}

void LocalApp::release_voice_capture_http_reservation(const char* stage)
{
    if (!voice_capture_http_reservation_) return;
    voice_capture_http_reservation_.release();
    ESP_LOGI(kTag, "VOICE_HTTP_GATE_RELEASED owner=I2S_RX stage=%s", stage);
    log_voice_heap_state(stage);
}

bool LocalApp::execute_voice_device_command(
    const network::VoiceDeviceCommand& command,
    int64_t now_us)
{
    voice_command_target_ = VoiceCommandTarget::kNone;
    switch (command.type) {
        case network::VoiceDeviceCommandType::kNone:
            return true;
        case network::VoiceDeviceCommandType::kStartTimer: {
            ESP_LOGI(kTag, "VOICE_TIMER_COMMAND durationMinutes=%u",
                     static_cast<unsigned>(command.timer_minutes));
            ESP_LOGI(kTag, "TIMER_START_REQUEST durationSeconds=%lu",
                     static_cast<unsigned long>(command.timer_minutes * 60U));
            const AppUpdate update = state_.start_timer_from_voice(
                command.timer_minutes, now_us);
            if (update.action != AppAction::kTimerStart || !state_.timer_running()) return false;
            const bool saved = timer_store_.save(state_.timer_duration_minutes());
            last_timer_remaining_second_ = UINT32_MAX;
            voice_command_target_ = VoiceCommandTarget::kTimer;
            ESP_LOGI(kTag,
                "VOICE_DEVICE_COMMAND_APPLY type=START_TIMER minutes=%u state=RUNNING nvsSaved=%s",
                static_cast<unsigned>(command.timer_minutes), saved ? "true" : "false");
            ESP_LOGI(kTag, "TIMER_START_SUCCESS deadline=%lld",
                     static_cast<long long>(now_us +
                         static_cast<int64_t>(command.timer_minutes) * 60LL * 1000000LL));
            return true;
        }
        case network::VoiceDeviceCommandType::kStartFocus: {
            ESP_LOGI(
                kTag,
                "VOICE_FOCUS_COMMAND action=START subjectCode=%s activityCode=%s",
                command.subject_code, command.activity_code);
            const AppUpdate update = state_.start_focus_from_voice(
                command.subject_code, command.activity_code, now_us);
            if (update.action != AppAction::kStart || !state_.running()) return false;
            ESP_LOGI(
                kTag,
                "FOCUS_LOCAL_ACTIVE_SET running=true sessionId=0 subject=%s activity=%s startedAtMonotonic=%lld",
                state_.selected_subject().name,
                state_.selected_activity().name,
                static_cast<long long>(now_us));
            const bool queued = provider_.begin_focus(
                command.subject_code, command.activity_code, now_us);
            if (!queued) {
                state_.rollback_focus_start_from_voice();
                return false;
            }
            provider_.request_sync(SyncTrigger::kFocusChanged);
            voice_command_target_ = VoiceCommandTarget::kHomeFocus;
            ESP_LOGI(kTag,
                "VOICE_DEVICE_COMMAND_APPLY type=START_FOCUS activityCode=%s state=RUNNING queued=true",
                command.activity_code);
            return true;
        }
        case network::VoiceDeviceCommandType::kStopFocus: {
            ESP_LOGI(kTag, "VOICE_FOCUS_COMMAND action=STOP subjectCode= activityCode=");
            if (!state_.running()) return false;
            const std::uint32_t duration = state_.elapsed_seconds(now_us);
            if (!provider_.finish_focus(duration, now_us)) return false;
            const AppUpdate update = state_.stop_focus_from_voice(now_us);
            if (update.action != AppAction::kComplete || state_.running()) return false;
            ESP_LOGI(
                kTag,
                "FOCUS_LOCAL_ACTIVE_CLEAR running=false durationSeconds=%lu",
                static_cast<unsigned long>(duration));
            provider_.request_sync(SyncTrigger::kFocusChanged);
            voice_command_target_ = VoiceCommandTarget::kHome;
            ESP_LOGI(kTag,
                "VOICE_DEVICE_COMMAND_APPLY type=STOP_FOCUS durationSeconds=%lu state=COMPLETED queued=true",
                static_cast<unsigned long>(duration));
            return true;
        }
        case network::VoiceDeviceCommandType::kSetAlarm: {
            unsigned hour = 0U;
            unsigned minute = 0U;
            char tail = '\0';
            if (std::sscanf(command.alarm_time, "%2u:%2u%c", &hour, &minute, &tail) != 2 ||
                hour > 23U || minute > 59U) return false;
            AlarmRecurrence recurrence{};
            if (std::strcmp(command.alarm_recurrence, "ONCE") == 0) {
                recurrence = AlarmRecurrence::kOnce;
                if (command.alarm_date[0] == '\0') return false;
            } else if (std::strcmp(command.alarm_recurrence, "DAILY") == 0) {
                recurrence = AlarmRecurrence::kDaily;
            } else if (std::strcmp(command.alarm_recurrence, "WEEKLY") == 0) {
                recurrence = AlarmRecurrence::kWeekly;
                if (command.alarm_weekday_mask == 0U) return false;
            } else {
                return false;
            }
            const AlarmPersistedData previous_alarms = state_.alarms().export_data();
            const AppUpdate update = state_.add_alarm_from_voice(
                static_cast<std::uint8_t>(hour),
                static_cast<std::uint8_t>(minute),
                recurrence,
                command.alarm_date,
                command.alarm_weekday_mask,
                command.alarm_label);
            if (update.action != AppAction::kAlarmCreated) return false;
            const bool saved = alarm_store_.save(state_.alarms());
            if (!saved) {
                state_.configure_alarms(previous_alarms);
                return false;
            }
            const AlarmEntry& created =
                state_.alarms().at(state_.alarms().count() - 1U);
            ESP_LOGI(kTag,
                "ALARM_CREATED id=%lu hour=%u minute=%u enabled=%s repeatType=%s",
                static_cast<unsigned long>(created.id),
                static_cast<unsigned>(created.hour),
                static_cast<unsigned>(created.minute),
                created.enabled ? "true" : "false",
                alarm_repeat_log_name(created.recurrence, created.weekday_mask));
            ESP_LOGI(kTag, "ALARM_STORE_STATE count=%u",
                     static_cast<unsigned>(state_.alarms().count()));
            voice_command_target_ = VoiceCommandTarget::kAlarm;
            ESP_LOGI(kTag,
                "VOICE_DEVICE_COMMAND_APPLY type=SET_ALARM time=%s recurrence=%s mask=%u nvsSaved=true",
                command.alarm_time, command.alarm_recurrence,
                static_cast<unsigned>(command.alarm_weekday_mask));
            return true;
        }
        case network::VoiceDeviceCommandType::kCancelAlarm: {
            unsigned hour = 0U;
            unsigned minute = 0U;
            char tail = '\0';
            if (std::sscanf(command.alarm_time, "%2u:%2u%c", &hour, &minute, &tail) != 2 ||
                hour > 23U || minute > 59U) return false;
            AlarmRecurrence recurrence{};
            if (std::strcmp(command.alarm_recurrence, "ONCE") == 0) {
                recurrence = AlarmRecurrence::kOnce;
                if (command.alarm_date[0] == '\0') return false;
            } else if (std::strcmp(command.alarm_recurrence, "DAILY") == 0) {
                recurrence = AlarmRecurrence::kDaily;
            } else if (std::strcmp(command.alarm_recurrence, "WEEKLY") == 0) {
                recurrence = AlarmRecurrence::kWeekly;
                if (command.alarm_weekday_mask == 0U) return false;
            } else {
                return false;
            }

            const std::size_t before_count = state_.alarms().count();
            ESP_LOGI(kTag,
                     "ALARM_CANCEL_REQUEST time=%s recurrence=%s date=%s mask=%u",
                     command.alarm_time, command.alarm_recurrence,
                     command.alarm_date,
                     static_cast<unsigned>(command.alarm_weekday_mask));
            ESP_LOGI(kTag, "ALARM_STORE_BEFORE count=%u",
                     static_cast<unsigned>(before_count));
            for (std::size_t index = 0U; index < before_count; ++index) {
                ESP_LOGI(kTag, "ALARM_STORE_BEFORE_ID id=%lu",
                         static_cast<unsigned long>(state_.alarms().at(index).id));
            }

            const AlarmPersistedData previous_alarms = state_.alarms().export_data();
            std::uint32_t removed_id = 0U;
            std::size_t match_count = 0U;
            const AppUpdate update = state_.remove_alarm_from_voice(
                static_cast<std::uint8_t>(hour),
                static_cast<std::uint8_t>(minute),
                recurrence,
                command.alarm_date,
                command.alarm_weekday_mask,
                removed_id,
                match_count);
            if (update.action != AppAction::kAlarmDelete) {
                ESP_LOGW(kTag,
                         "ALARM_DELETE_RESULT success=false alarmId=%lu matches=%u reason=%s",
                         static_cast<unsigned long>(removed_id),
                         static_cast<unsigned>(match_count),
                         match_count == 0U ? "NOT_FOUND" : "AMBIGUOUS");
                voice_error_detail_ = match_count == 0U
                    ? "没有找到这个闹钟"
                    : "找到多个相同闹钟，请在列表中确认";
                return false;
            }
            if (!alarm_store_.save(state_.alarms())) {
                state_.configure_alarms(previous_alarms);
                ESP_LOGE(kTag,
                         "ALARM_DELETE_RESULT success=false alarmId=%lu matches=1 reason=NVS_SAVE",
                         static_cast<unsigned long>(removed_id));
                voice_error_detail_ = "闹钟删除失败";
                return false;
            }
            ESP_LOGI(kTag,
                     "ALARM_DELETE_RESULT success=true alarmId=%lu matches=1 nvsSaved=true",
                     static_cast<unsigned long>(removed_id));
            ESP_LOGI(kTag, "ALARM_STORE_AFTER count=%u",
                     static_cast<unsigned>(state_.alarms().count()));
            for (std::size_t index = 0U; index < state_.alarms().count(); ++index) {
                ESP_LOGI(kTag, "ALARM_STORE_AFTER_ID id=%lu",
                         static_cast<unsigned long>(state_.alarms().at(index).id));
            }
            voice_command_target_ = VoiceCommandTarget::kAlarm;
            ESP_LOGI(kTag,
                     "VOICE_DEVICE_COMMAND_APPLY type=CANCEL_ALARM alarmId=%lu nvsSaved=true",
                     static_cast<unsigned long>(removed_id));
            return true;
        }
        case network::VoiceDeviceCommandType::kCancelAllAlarms: {
            const std::size_t before_count = state_.alarms().count();
            ESP_LOGI(kTag, "ALARM_CANCEL_ALL_REQUEST");
            ESP_LOGI(kTag, "ALARM_STORE_BEFORE count=%u",
                     static_cast<unsigned>(before_count));
            for (std::size_t index = 0U; index < before_count; ++index) {
                ESP_LOGI(kTag, "ALARM_STORE_BEFORE_ID id=%lu",
                         static_cast<unsigned long>(state_.alarms().at(index).id));
            }
            if (before_count == 0U) {
                ESP_LOGI(kTag, "ALARM_CANCEL_ALL_RESULT success=false deletedCount=0 reason=EMPTY");
                voice_error_detail_ = "当前没有已设置的闹钟";
                return false;
            }
            const AlarmPersistedData previous_alarms = state_.alarms().export_data();
            const std::size_t deleted_count = state_.remove_all_alarms();
            const bool saved = alarm_store_.save(state_.alarms());
            if (!saved || state_.alarms().count() != 0U) {
                state_.configure_alarms(previous_alarms);
                ESP_LOGE(kTag,
                         "ALARM_CANCEL_ALL_RESULT success=false deletedCount=%u nvsSaved=%s",
                         static_cast<unsigned>(deleted_count), saved ? "true" : "false");
                voice_error_detail_ = "闹钟删除失败";
                return false;
            }
            ESP_LOGI(kTag,
                     "ALARM_CANCEL_ALL_RESULT success=true deletedCount=%u nvsSaved=true",
                     static_cast<unsigned>(deleted_count));
            ESP_LOGI(kTag, "ALARM_STORE_AFTER count=0");
            voice_command_target_ = VoiceCommandTarget::kAlarm;
            ESP_LOGI(kTag,
                     "VOICE_DEVICE_COMMAND_APPLY type=CANCEL_ALL_ALARMS nvsSaved=true");
            return true;
        }
        case network::VoiceDeviceCommandType::kRequestDeepSleep:
            return queue_voice_deep_sleep(now_us);
    }
    return false;
}

void LocalApp::finish_voice_device_command(int64_t)
{
    switch (voice_command_target_) {
        case VoiceCommandTarget::kNone:
            return;
        case VoiceCommandTarget::kHome:
        case VoiceCommandTarget::kHomeFocus:
            state_.show_home_root();
            break;
        case VoiceCommandTarget::kTimer:
            state_.show_timer_root();
            break;
        case VoiceCommandTarget::kAlarm:
            state_.show_alarm_root();
            break;
        case VoiceCommandTarget::kDeepSleep:
            voice_command_target_ = VoiceCommandTarget::kNone;
            if (pending_deep_sleep_) {
                pending_deep_sleep_ = false;
                enter_deep_sleep_now(DeepSleepRequestSource::kVoice, esp_timer_get_time());
            }
            return;
    }
    ESP_LOGI(kTag, "VOICE_DEVICE_COMMAND_VIEW state=%s", app_screen_name(state_.screen()));
    voice_command_target_ = VoiceCommandTarget::kNone;
}

void LocalApp::render_voice_activity(int64_t now_us)
{
    if (state_.screen() != AppScreen::kListening ||
        now_us - last_voice_animation_frame_us_ < kListeningFrameIntervalUs) {
        return;
    }
    last_voice_animation_frame_us_ = now_us;
    const uint32_t elapsed_ms = voice_recorder_.elapsed_ms();
    format_voice_elapsed(voice_elapsed_text_, sizeof(voice_elapsed_text_), elapsed_ms);
    const VoiceLevelMetrics metrics = voice_recorder_.level_metrics();
    smoothed_voice_level_ = ui::smooth_voice_level(
        smoothed_voice_level_, metrics.rms, metrics.peak);
    ui::screens::draw_voice_listening_activity(
        ui_.canvas(),
        voice_elapsed_text_,
        smoothed_voice_level_,
        static_cast<uint32_t>(std::max<int64_t>(
            0, now_us - voice_listening_started_us_) / 1000LL));
    present_region(ui::screens::kVoiceListeningDynamicRect, "VOICE_LISTENING");
}

void LocalApp::render_voice_sending_frame(int64_t now_us)
{
    if (state_.screen() != AppScreen::kVoiceSending ||
        now_us - last_voice_animation_frame_us_ < kSendingFrameIntervalUs) {
        return;
    }
    last_voice_animation_frame_us_ = now_us;
    ui::screens::draw_voice_sending_animation(
        ui_.canvas(),
        static_cast<uint32_t>(std::max<int64_t>(
            0, now_us - voice_sending_started_us_) / 1000LL));
    present_region(ui::screens::kVoiceSendingAnimationRect, "VOICE_SENDING");
}

void LocalApp::render_voice_speaking_frame(int64_t now_us)
{
    if (state_.screen() != AppScreen::kVoiceSpeaking ||
        now_us - last_voice_animation_frame_us_ < kSendingFrameIntervalUs) {
        return;
    }
    last_voice_animation_frame_us_ = now_us;
    ui::screens::draw_voice_speaking_animation(
        ui_.canvas(),
        static_cast<std::uint32_t>(std::max<std::int64_t>(
            0, now_us - voice_speaking_started_us_) / 1000LL));
    present_region(ui::screens::kVoiceSpeakingAnimationRect, "VOICE_SPEAKING");
    const ui::VoicePageModel model = make_voice_response_page(
        ui::VoiceState::kSpeaking, now_us);
    ui::screens::draw_voice_response_viewport(ui_.canvas(), model);
    present_region(ui::screens::kVoiceResponseViewportRect, "VOICE_RESPONSE_TEXT");
}
#endif

void LocalApp::render_running_timer(int64_t now_us)
{
    const uint32_t elapsed = state_.elapsed_seconds(now_us);
    if (elapsed == last_timer_second_) {
        return;
    }
    last_timer_second_ = elapsed;
    format_elapsed(elapsed_text_, sizeof(elapsed_text_), elapsed);
    ui::screens::draw_running_timer(ui_.canvas(), elapsed_text_);
    present_region(ui::screens::kRunningTimerRect, "FOCUS_ELAPSED");
}

void LocalApp::render_home_focus_timer(int64_t now_us)
{
    if (state_.screen() != AppScreen::kHome || !state_.running()) return;
    const uint32_t elapsed = state_.elapsed_seconds(now_us);
    if (elapsed == last_timer_second_) return;
    last_timer_second_ = elapsed;
    if (elapsed % 10U == 0U && elapsed != last_home_focus_log_second_) {
        last_home_focus_log_second_ = elapsed;
        ESP_LOGI(
            kTag,
            "HOME_FOCUS_RENDER active=true subject=%s activity=%s elapsedSeconds=%lu",
            state_.selected_subject().name,
            state_.selected_activity().name,
            static_cast<unsigned long>(elapsed));
    }
    format_elapsed(elapsed_text_, sizeof(elapsed_text_), elapsed);
    ui::screens::draw_home_focus_elapsed(ui_.canvas(), elapsed_text_);
    present_region(ui::screens::kHomeFocusElapsedRect, "HOME_FOCUS_ELAPSED");
}

void LocalApp::render_timer_countdown(int64_t now_us)
{
    if ((state_.screen() != AppScreen::kTimer &&
         state_.screen() != AppScreen::kTimerDetail) ||
        !state_.timer_running()) return;
    const std::uint32_t remaining = state_.timer_remaining_seconds(now_us);
    if (remaining == last_timer_remaining_second_) return;
    last_timer_remaining_second_ = remaining;
    ui::screens::draw_timer_countdown(ui_.canvas(), remaining);
    present_region(ui::screens::kTimerCountdownRect, "TIMER_COUNTDOWN");
}

void LocalApp::render_feedback_frame(int64_t now_us)
{
    if (now_us - last_feedback_frame_us_ < kFeedbackFrameIntervalUs) {
        return;
    }
    last_feedback_frame_us_ = now_us;
    auto model = make_ui_model(state_.elapsed_seconds(now_us), now_us);
    ui::screens::draw_completion_feedback(
        ui_.canvas(), model, state_.feedback_elapsed_ms(now_us));
    present_frame("COMPLETION_FEEDBACK");
}

#if SPARK_BLE_PROVISIONING
bool LocalApp::start_wifi_provisioning()
{
    if (!is_root_screen(state_.screen()) || provisioning_) return false;
    if (!connectivity::terminal_connectivity().enter_provisioning(
            provisioning_device_name_, sizeof(provisioning_device_name_),
            provisioning_code_, sizeof(provisioning_code_))) {
        ESP_LOGE(kTag, "WIFI_PROVISION_START_FAILED");
        return false;
    }
    provisioning_ = true;
    ui::screens::draw_ble_provisioning(
        ui_.canvas(), provisioning_device_name_, provisioning_code_);
    present_frame("WIFI_PROVISIONING");
    ESP_LOGI(kTag, "STATE WIFI_PROVISIONING code=hidden BLE=on bootstrap=off");
    return true;
}

bool LocalApp::service_wifi_provisioning(int64_t now_us)
{
    if (!provisioning_) return false;
    auto& terminal = connectivity::terminal_connectivity();
    if (terminal.provisioning_expired()) {
        ESP_LOGW(kTag, "DEVICE_PROVISION_TIMEOUT BLE=stopping");
        terminal.leave_provisioning();
        provisioning_ = false;
        device_not_paired_visible_ = !terminal.has_device_token();
        no_wifi_visible_ = !device_not_paired_visible_ && !terminal.wifi_connected();
        wifi_notice_deadline_us_ = now_us;
        render_full(now_us);
        ESP_LOGI(kTag, "STATE WIFI_PROVISIONING -> ROOT reason=timeout");
        return true;
    }
    if (!terminal.consume_provisioning_success()) return false;
    if (!terminal.wifi_connected() || !terminal.has_device_token()) {
        ESP_LOGE(kTag, "DEVICE_READY_REJECTED ip_or_token_missing BLE=kept-on");
        return false;
    }
    ESP_LOGI(kTag, "DEVICE_PROVISION_SUCCESS ip=ready token=stored-hidden BLE=stopping");
    terminal.leave_provisioning();
    provisioning_ = false;
    device_not_paired_visible_ = false;
    no_wifi_visible_ = false;
    wifi_notice_deadline_us_ = now_us + kWifiNoticeDelayUs;
    provider_.set_online(true);
    provider_.request_sync(SyncTrigger::kConnectivityRestored);
    render_full(now_us);
    ESP_LOGI(kTag, "STATE WIFI_PROVISIONING -> ROOT");
    return true;
}

bool LocalApp::service_network_notice(int64_t now_us)
{
    if (provisioning_) return false;
    auto& terminal = connectivity::terminal_connectivity();
    const bool token_present = terminal.has_device_token();
    const bool online = terminal.wifi_connected();
    if (!network_state_known_ || online != last_network_online_) {
        network_state_known_ = true;
        last_network_online_ = online;
        provider_.set_online(online && token_present);
    }
    if (!is_root_screen(state_.screen())) return false;
    if (online) wifi_notice_deadline_us_ = now_us + kWifiNoticeDelayUs;
    const bool show_device_not_paired = !token_present;
    // Real snapshots remain visible while offline. Their source badge makes
    // stale/no-cache state explicit instead of replacing them with demo data.
    const bool show_no_wifi = false;
    if (show_device_not_paired == device_not_paired_visible_ &&
        show_no_wifi == no_wifi_visible_) {
        return false;
    }
    device_not_paired_visible_ = show_device_not_paired;
    no_wifi_visible_ = show_no_wifi;
    render_full(now_us);
    ESP_LOGI(
        kTag,
        "HOME_NETWORK_NOTICE state=%s",
        show_device_not_paired ? "DEVICE_NOT_PAIRED" :
        (show_no_wifi ? "NO_WIFI" : "READY"));
    return true;
}
#endif

void LocalApp::apply_update(AppUpdate update, int64_t now_us)
{
    if (update.action == AppAction::kStart) {
        const bool queued = provider_.begin_focus(
            state_.selected_subject().code,
            state_.selected_activity().code,
            now_us);
        ESP_LOGI(
            kTag,
            "ACTION START activityCode=%s activity=%s storage=%s queued=%s",
            state_.selected_activity().code,
            state_.selected_activity().focus_label,
            provider_.focus_write_mode_name(),
            queued ? "true" : "false");
        if (!queued) {
            state_.rollback_focus_start();
            update.visual_changed = true;
        }
    } else if (update.action == AppAction::kComplete) {
        const bool queued = provider_.finish_focus(
            state_.last_completed().duration_seconds, now_us);
        ESP_LOGI(
            kTag,
            "ACTION COMPLETE activityCode=%s durationSeconds=%lu storage=%s queued=%s",
            state_.last_completed().activity->code,
            static_cast<unsigned long>(state_.last_completed().duration_seconds),
            provider_.focus_write_mode_name(),
            queued ? "true" : "false");
        if (!queued) {
            state_.rollback_focus_completion(now_us);
            update.visual_changed = true;
        }
    } else if (update.action == AppAction::kVolumePreview) {
#if SPARK_VOICE_ENABLED
        voice_playback_.set_volume_percent(state_.voice_volume_percent());
#endif
        ESP_LOGI(
            kTag,
            "VOICE_VOLUME_PREVIEW percent=%u gainPerMille=%lu",
            static_cast<unsigned>(state_.voice_volume_percent()),
            static_cast<unsigned long>(
                audio::voice_volume_gain_per_mille(state_.voice_volume_percent())));
    } else if (update.action == AppAction::kVolumeSave) {
        const std::uint8_t percent = state_.voice_volume_percent();
#if SPARK_VOICE_ENABLED
        voice_playback_.set_volume_percent(percent);
#endif
        const bool saved = voice_volume_store_.save(percent);
        volume_saved_until_us_ = saved ? now_us + 900LL * 1000LL : 0;
        ESP_LOGI(kTag, "VOICE_VOLUME_CONFIRM percent=%u saved=%s",
                 static_cast<unsigned>(percent), saved ? "true" : "false");
    } else if (update.action == AppAction::kVolumeRestore) {
        const std::uint8_t percent = state_.voice_volume_percent();
#if SPARK_VOICE_ENABLED
        voice_playback_.set_volume_percent(percent);
#endif
        ESP_LOGI(kTag, "VOICE_VOLUME_CANCEL restoredPercent=%u nvsWrite=false",
                 static_cast<unsigned>(percent));
    } else if (update.action == AppAction::kBrightnessPreview) {
        ui_.set_brightness_percent(state_.brightness_percent());
        ESP_LOGI(kTag, "BRIGHTNESS_PREVIEW percent=%u",
                 static_cast<unsigned>(state_.brightness_percent()));
    } else if (update.action == AppAction::kBrightnessSave) {
        const std::uint8_t percent = state_.brightness_percent();
        ui_.set_brightness_percent(percent);
        const bool saved = brightness_store_.save(percent);
        brightness_saved_until_us_ = saved ? now_us + 900LL * 1000LL : 0;
        ESP_LOGI(kTag, "BRIGHTNESS_CONFIRM percent=%u saved=%s",
                 static_cast<unsigned>(percent), saved ? "true" : "false");
    } else if (update.action == AppAction::kBrightnessRestore) {
        ui_.set_brightness_percent(state_.brightness_percent());
        ESP_LOGI(kTag, "BRIGHTNESS_CANCEL restoredPercent=%u nvsWrite=false",
                 static_cast<unsigned>(state_.brightness_percent()));
    } else if (update.action == AppAction::kWifiActivate) {
#if SPARK_BLE_PROVISIONING
        wifi_ui_snapshot_ = connectivity::terminal_connectivity().wifi_ui_snapshot();
        const std::size_t selected = state_.wifi_entry_index();
        if (selected < wifi_ui_snapshot_.network_count &&
            wifi_ui_snapshot_.networks[selected].saved) {
            const bool started = connectivity::terminal_connectivity().connect_saved_network(
                wifi_ui_snapshot_.networks[selected].ssid);
            std::snprintf(wifi_status_text_, sizeof(wifi_status_text_),
                          started ? "正在连接" : "连接失败");
            ESP_LOGI(kTag, "WIFI_SETTINGS_SWITCH saved=true result=%s",
                     started ? "STARTED" : "FAILED");
            update.visual_changed = true;
        } else {
            ESP_LOGI(kTag, "WIFI_SETTINGS_NEW_NETWORK action=APP_PROVISIONING");
            start_wifi_provisioning();
            update.visual_changed = false;
        }
#endif
    } else if (update.action == AppAction::kTimerStart) {
        const std::uint16_t minutes = state_.timer_duration_minutes();
        const bool saved = timer_store_.save(minutes);
        last_timer_remaining_second_ = UINT32_MAX;
        ESP_LOGI(
            kTag,
            "TIMER_START minutes=%u endUs=%lld nvsSaved=%s backend=false",
            static_cast<unsigned>(minutes),
            static_cast<long long>(state_.timer_end_us()),
            saved ? "true" : "false");
    } else if (update.action == AppAction::kTimerPause) {
        ESP_LOGI(kTag, "TIMER_PAUSE remainingUs=%lld",
                 static_cast<long long>(state_.timer_paused_remaining_us()));
    } else if (update.action == AppAction::kTimerResume) {
        last_timer_remaining_second_ = UINT32_MAX;
        ESP_LOGI(kTag, "TIMER_RESUME endUs=%lld",
                 static_cast<long long>(state_.timer_end_us()));
    } else if (update.action == AppAction::kTimerCancel) {
        ESP_LOGI(kTag, "TIMER_CANCEL backend=false focusDataChanged=false");
    } else if (update.action == AppAction::kTimerAlarmStart) {
#if SPARK_VOICE_ENABLED
        preempt_voice_for_timer_alarm(now_us, state_.timer_interrupted_screen());
#endif
        ESP_LOGI(
            kTag,
            "TIMER_ALARM_ENTER minutes=%u interruptedState=%s",
            static_cast<unsigned>(state_.timer_duration_minutes()),
            app_screen_name(state_.timer_interrupted_screen()));
    } else if (update.action == AppAction::kTimerAlarmStop) {
#if SPARK_VOICE_ENABLED
        stop_timer_alarm_audio();
#endif
        ESP_LOGI(kTag, "TIMER_ALARM_DISMISS AMP_SD=LOW");
    } else if (update.action == AppAction::kAlarmCreated) {
        const bool saved = alarm_store_.save(state_.alarms());
        if (state_.alarms().count() != 0U) {
            const AlarmEntry& created =
                state_.alarms().at(state_.alarms().count() - 1U);
            ESP_LOGI(kTag,
                "ALARM_CREATED id=%lu hour=%u minute=%u enabled=%s repeatType=%s",
                static_cast<unsigned long>(created.id),
                static_cast<unsigned>(created.hour),
                static_cast<unsigned>(created.minute),
                created.enabled ? "true" : "false",
                alarm_repeat_log_name(created.recurrence, created.weekday_mask));
        }
        ESP_LOGI(kTag, "ALARM_STORE_STATE count=%u",
                 static_cast<unsigned>(state_.alarms().count()));
        ESP_LOGI(kTag, "ALARM_SAVE type=CREATE nvsSaved=%s",
                 saved ? "true" : "false");
    } else if (update.action == AppAction::kAlarmSave) {
        const bool saved = alarm_store_.save(state_.alarms());
        ESP_LOGI(kTag, "ALARM_SAVE type=EDIT count=%u nvsSaved=%s",
                 static_cast<unsigned>(state_.alarms().count()),
                 saved ? "true" : "false");
        ESP_LOGI(kTag, "ALARM_STORE_STATE count=%u",
                 static_cast<unsigned>(state_.alarms().count()));
    } else if (update.action == AppAction::kAlarmDelete) {
        const bool saved = alarm_store_.save(state_.alarms());
        ESP_LOGI(kTag, "ALARM_DELETE count=%u nvsSaved=%s",
                 static_cast<unsigned>(state_.alarms().count()),
                 saved ? "true" : "false");
        ESP_LOGI(kTag, "ALARM_STORE_STATE count=%u",
                 static_cast<unsigned>(state_.alarms().count()));
    } else if (update.action == AppAction::kAlarmRingStart) {
        const bool saved = alarm_store_.save(state_.alarms());
#if SPARK_VOICE_ENABLED
        preempt_voice_for_timer_alarm(now_us, state_.alarm_interrupted_screen());
#endif
        ESP_LOGI(kTag, "ALARM_RING_START index=%u nvsSaved=%s",
                 static_cast<unsigned>(state_.ringing_alarm_index()),
                 saved ? "true" : "false");
    } else if (update.action == AppAction::kAlarmRingStop) {
#if SPARK_VOICE_ENABLED
        stop_timer_alarm_audio();
#endif
        const bool saved = alarm_store_.save(state_.alarms());
        ESP_LOGI(kTag, "ALARM_RING_STOP AMP_SD=LOW remaining=%u nvsSaved=%s",
                 static_cast<unsigned>(state_.alarms().count()),
                 saved ? "true" : "false");
    } else if (update.action == AppAction::kAlarmCleanup) {
        const bool saved = alarm_store_.save(state_.alarms());
        ESP_LOGI(kTag,
                 "EXPIRED_ONE_SHOT_CLEANUP remaining=%u nvsSaved=%s",
                 static_cast<unsigned>(state_.alarms().count()),
                 saved ? "true" : "false");
#if SPARK_VOICE_ENABLED
    } else if (update.action == AppAction::kVoiceStart) {
        start_voice_recording(now_us);
        update.visual_changed = true;
    } else if (update.action == AppAction::kVoiceSubmit) {
        submit_voice_recording(false, now_us);
        update.visual_changed = true;
    } else if (update.action == AppAction::kVoiceCancel) {
        cancel_voice_recording(now_us);
        update.visual_changed = true;
    } else if (update.action == AppAction::kVoicePlaybackCancel) {
        cancel_voice_playback(now_us);
        update.visual_changed = true;
#endif
    }

    if (update.visual_changed) {
        if (state_.screen() == AppScreen::kHome ||
            state_.screen() == AppScreen::kSchedule ||
            state_.screen() == AppScreen::kScheduleDay ||
            state_.screen() == AppScreen::kAchievements) {
            provider_.request_sync(SyncTrigger::kPageEnter);
        }
        render_full(now_us);
    }
}

#if SPARK_VOICE_ENABLED
void LocalApp::preempt_voice_for_timer_alarm(
    int64_t now_us,
    AppScreen interrupted)
{
    if (voice_recorder_.active()) {
        const esp_err_t stopped = voice_recorder_.cancel();
        ESP_LOGI(
            kTag,
            "TIMER_ALARM_PREEMPT source=VOICE_RX result=%s",
            esp_err_to_name(stopped));
    }
    release_voice_capture_http_reservation("timer_alarm_preempt");
    if (active_voice_generation_ != 0U || interrupted == AppScreen::kVoiceSending) {
        const std::uint32_t generation = active_voice_generation_;
        active_voice_generation_ = 0U;
        voice_worker_.cancel_generation(generation);
        ESP_LOGI(
            kTag,
            "TIMER_ALARM_PREEMPT source=VOICE_HTTP generation=%lu",
            static_cast<unsigned long>(generation));
    }
    if (voice_playback_.active() || active_playback_generation_ != 0U ||
        interrupted == AppScreen::kVoiceSpeaking) {
        const std::uint32_t generation = active_playback_generation_;
        active_playback_generation_ = 0U;
        voice_playback_.cancel_generation(generation);
        voice_worker_.cancel_active_response(active_response_id_);
        ESP_LOGI(
            kTag,
            "TIMER_ALARM_PREEMPT source=VOICE_TX generation=%lu AMP_SD=LOW",
            static_cast<unsigned long>(generation));
    }
    active_response_id_[0] = '\0';
    voice_listening_started_us_ = 0;
    voice_sending_started_us_ = 0;
    voice_speaking_started_us_ = 0;
    last_voice_animation_frame_us_ = 0;
    VoiceRecorder::ensure_amp_muted();
    timer_alarm_pending_ = true;
    service_timer_alarm_audio();
    (void)now_us;
}

void LocalApp::service_timer_alarm_audio()
{
    if (!timer_alarm_pending_ ||
        (state_.screen() != AppScreen::kTimerAlarm &&
         state_.screen() != AppScreen::kAlarmRinging)) return;
    // I2S0 is half-duplex. Never create alarm TX until both existing RX and TX
    // owners have fully torn down their channels.
    if (voice_recorder_.active() || voice_playback_.active()) return;
    timer_alarm_pending_ = false;
    log_voice_heap_state("before_alarm_worker_create");
    const bool started = timer_alarm_.trigger(state_.timer_duration_minutes());
    log_voice_heap_state(started
        ? "after_alarm_worker_create" : "alarm_worker_create_failed");
    if (!started) {
        ESP_LOGE(kTag, "TIMER_ALARM_NO_MEMORY worker on-demand create failed");
    }
    ESP_LOGI(
        kTag,
        "TIMER_ALARM_AUDIO_HANDOFF rxActive=false txActive=false started=%s",
        started ? "true" : "false");
}

void LocalApp::stop_timer_alarm_audio()
{
    timer_alarm_pending_ = false;
    timer_alarm_.stop();
    VoiceRecorder::ensure_amp_muted();
}
#endif

void LocalApp::process_ec11_rotation(
    int detents,
    int64_t now_us,
    int64_t captured_input_us)
{
    if (detents == 0) {
        return;
    }
    const AppScreen before = state_.screen();
    const bool root_navigation = is_root_screen(before);
    const int64_t input_us = root_navigation
        ? (captured_input_us > 0 ? captured_input_us : esp_timer_get_time())
        : now_us;
    const bool sync_in_progress = root_navigation && provider_.sync_in_progress();
    const std::size_t old_top_line = state_.voice_response_top_line();
    ESP_LOGI(kTag, "INPUT EC11 %s count=%d", detents > 0 ? "CW" : "CCW", detents);
    if (root_navigation) {
        ESP_LOGI(
            kTag,
            "ROOT_NAV_INPUT timestamp=%lld state=%s delta=%d",
            static_cast<long long>(input_us / 1000LL),
            app_screen_name(before),
            detents);
    }
    ESP_LOGI(
        kTag,
        "VOICE_ENCODER_RAW state=%s delta=%d",
        app_screen_name(before),
        detents);
    AppUpdate update = state_.on_ec11_rotation(detents, input_us);
    if (root_navigation) {
        const int64_t state_changed_us = esp_timer_get_time();
        ESP_LOGI(
            kTag,
            "ROOT_NAV_STATE_CHANGED timestamp=%lld oldState=%s newState=%s",
            static_cast<long long>(state_changed_us / 1000LL),
            app_screen_name(before),
            app_screen_name(state_.screen()));
        root_nav_latency_ = {
            true,
            sync_in_progress,
            input_us,
            state_changed_us,
        };
    }
    const char* const consumer =
        before == AppScreen::kVoiceResult ? "VOICE_RESULT" :
        before == AppScreen::kVoiceSpeaking ? "VOICE_SPEAKING" :
        is_root_screen(before) ? "ROOT_NAVIGATION" : "PAGE_LOCAL";
    ESP_LOGI(
        kTag,
        "VOICE_ENCODER_DISPATCH state=%s consumer=%s direction=%s",
        app_screen_name(before),
        consumer,
        detents > 0 ? "CW" : "CCW");
    apply_update(update, input_us);
    if (before == AppScreen::kVoiceSpeaking || before == AppScreen::kVoiceResult) {
        ESP_LOGI(
            kTag,
            "VOICE_TEXT_SCROLL direction=%s old=%u new=%u max=%u",
            detents > 0 ? "CW" : "CCW",
            static_cast<unsigned>(old_top_line),
            static_cast<unsigned>(state_.voice_response_top_line()),
            static_cast<unsigned>(state_.voice_response_max_scroll()));
    }
}

void LocalApp::process_ec11_click(int64_t now_us)
{
    ESP_LOGI(kTag, "INPUT EC11 CLICK");
    const AppScreen before = state_.screen();
    const AppUpdate update = state_.on_ec11_click(now_us);
    if (before == AppScreen::kSubjectMenu &&
        state_.screen() == AppScreen::kActivityMenu) {
        ESP_LOGI(
            kTag,
            "SELECT subject=%s code=%s",
            state_.selected_subject().name,
            state_.selected_subject().code);
    } else if (before == AppScreen::kActivityMenu &&
               state_.screen() == AppScreen::kReadyToStart) {
        ESP_LOGI(
            kTag,
            "SELECT activity=%s code=%s",
            state_.selected_activity().focus_label,
            state_.selected_activity().code);
    }
    apply_update(update, now_us);
}

void LocalApp::process_ec11_long_press(int64_t now_us)
{
    ESP_LOGI(kTag, "INPUT EC11 LONG");
    apply_update(state_.on_ec11_long_press(now_us), now_us);
}

void LocalApp::process_button(
    const char* name,
    input::ButtonEvent event,
    bool green,
    int64_t now_us)
{
    if (event == input::ButtonEvent::kNone) {
        return;
    }

    if (focus_recovery_.required) {
        if (event == input::ButtonEvent::kShort) handle_focus_recovery(green, now_us);
        return;
    }

#if SPARK_BLE_PROVISIONING
    if (provisioning_) {
        if (!green) {
            ESP_LOGI(kTag, "WIFI_PROVISION_CANCEL BLE=stopping");
            connectivity::terminal_connectivity().leave_provisioning();
            provisioning_ = false;
            device_not_paired_visible_ =
                !connectivity::terminal_connectivity().has_device_token();
            no_wifi_visible_ = !device_not_paired_visible_ &&
                !connectivity::terminal_connectivity().wifi_connected();
            wifi_notice_deadline_us_ = now_us;
            render_full(now_us);
        }
        return;
    }
#endif

    if (event == input::ButtonEvent::kLong) {
        ESP_LOGI(kTag, "INPUT %s_LONG", name);
        if (!green) {
            enter_deep_sleep_now(DeepSleepRequestSource::kRed, now_us);
            return;
        }
#if SPARK_BLE_PROVISIONING
        if (green && start_wifi_provisioning()) {
            return;
        }
#endif
        ESP_LOGW(
            kTag,
            "ACTION %s_LONG ignored: BLE/power action is not implemented in LOCAL_INTERACTIVE",
            name);
        return;
    }

    if (green) {
        ESP_LOGI(kTag, "INPUT GREEN_SHORT state=%s", app_screen_name(state_.screen()));
    } else {
        ESP_LOGI(kTag, "INPUT %s_SHORT", name);
    }
#if !SPARK_VOICE_ENABLED
    if (green && state_.screen() == AppScreen::kVoiceHome) {
        ESP_LOGW(kTag, "ACTION VOICE ignored: local capture is enabled only in LOCAL_INTERACTIVE");
        return;
    }
#endif
    if (green && state_.screen() == AppScreen::kReadyToStart &&
        !provider_.focus_commands_enabled()) {
        ESP_LOGW(
            kTag,
            "ACTION START blocked: DEVICE_API is read-only until durable command FIFO is implemented");
        return;
    }
    apply_update(
        green ? state_.on_green_short(now_us) : state_.on_red_short(now_us),
        now_us);
}

[[noreturn]] void LocalApp::run()
{
    ESP_ERROR_CHECK(encoder_.init());
    ESP_ERROR_CHECK(buttons_.init());
    ESP_ERROR_CHECK(battery_.init() ? ESP_OK : ESP_FAIL);
    guard_red_wake_release();
    log_main_stack_hwm("after_input_init");
    const bool deep_sleep_wake = deep_sleep_runtime::is_deep_sleep_wake();
    const DeepSleepRecord sleep_record = deep_sleep_runtime::read_record();
    const bool sleep_record_valid = deep_sleep_record_valid(sleep_record);
    const std::int64_t wake_utc = deep_sleep_runtime::current_utc_seconds();
    const std::int64_t slept_seconds = sleep_record_valid && wake_utc > 0
        ? std::max<std::int64_t>(0, wake_utc - sleep_record.sleep_started_utc)
        : 0;
    const TimerSleepRestore timer_restore = restore_timer_from_deep_sleep_record(
        sleep_record, deep_sleep_wake, wake_utc);
    ESP_LOGI(
        kTag,
        "DEEP_SLEEP_WAKE cause=%s sleepDuration=%lld recordValid=%s",
        deep_sleep_runtime::wake_cause_name(),
        static_cast<long long>(slept_seconds),
        sleep_record_valid ? "true" : "false");
    deep_sleep_runtime::consume_record();
    ESP_LOGI(kTag, "DEEP_SLEEP_RECORD_CONSUMED");
    const std::uint8_t stored_voice_volume = voice_volume_store_.load();
    state_.configure_voice_volume(stored_voice_volume);
    const std::uint8_t stored_brightness = brightness_store_.load();
    state_.configure_brightness(stored_brightness);
    ESP_ERROR_CHECK(ui_.set_brightness_percent(stored_brightness) ? ESP_OK : ESP_FAIL);
    const std::uint16_t stored_timer_minutes = timer_store_.load();
    state_.configure_timer_last_minutes(stored_timer_minutes);
    ESP_LOGI(
        kTag,
        "TIMER_CONFIG lastMinutes=%u defaultIfMissing=%u range=1..180",
        static_cast<unsigned>(stored_timer_minutes),
        static_cast<unsigned>(kDefaultTimerMinutes));
    bool timer_restored = false;
    switch (timer_restore.state) {
        case TimerSleepRestoreState::kNone:
            break;
        case TimerSleepRestoreState::kRunning:
            timer_restored = state_.restore_timer_running_from_sleep(
                timer_restore.duration_minutes,
                timer_restore.remaining_seconds,
                esp_timer_get_time());
            break;
        case TimerSleepRestoreState::kPaused:
            timer_restored = state_.restore_timer_paused_from_sleep(
                timer_restore.duration_minutes,
                timer_restore.remaining_seconds);
            break;
        case TimerSleepRestoreState::kRinging:
            timer_restored = state_.restore_timer_ringing_from_sleep(
                timer_restore.duration_minutes);
            timer_restored_ringing_ = timer_restored;
            break;
    }
    ESP_LOGI(
        kTag,
        "TIMER_SLEEP_RESTORE remaining=%lu valid=%s state=%u",
        static_cast<unsigned long>(timer_restore.remaining_seconds),
        timer_restored ? "true" : "false",
        static_cast<unsigned>(timer_restore.state));
    AlarmModel stored_alarms{};
    const bool alarms_loaded = alarm_store_.load(stored_alarms);
    if (alarms_loaded) state_.configure_alarms(stored_alarms.export_data());
    ESP_LOGI(kTag, "ALARM_LOAD count=%u source=%s",
             static_cast<unsigned>(state_.alarms().count()),
             alarms_loaded ? "NVS" : "DEFAULT_EMPTY");
    ESP_LOGI(kTag, "ALARM_STORE_STATE count=%u",
             static_cast<unsigned>(state_.alarms().count()));
#if SPARK_VOICE_ENABLED
    log_voice_heap_state("before_worker_init");
    ESP_ERROR_CHECK(VoiceRecorder::ensure_amp_muted());
    voice_playback_.set_volume_percent(stored_voice_volume);
    voice_worker_ready_ = voice_worker_.start();
    log_voice_heap_state("after_http_worker_init");
    if (!voice_worker_ready_) {
        ESP_LOGE(kTag, "VOICE_NO_MEMORY worker initialization failed");
    } else {
        ESP_LOGI(
            kTag,
            "voice worker ready stackBytes=%lu jsonBytes=%u BLE=on-demand",
            static_cast<unsigned long>(network::VoiceRequestWorker::kTaskStackBytes),
            static_cast<unsigned>(network::VoiceRequestWorker::kJsonResponseCapacity));
    }
    ESP_LOGI(
        kTag,
        "voice playback deferred stackBytes=%lu lifecycle=ON_DEMAND_ONE_SHOT halfDuplex=true",
        static_cast<unsigned long>(VoicePlaybackWorker::kTaskStackBytes));
    ESP_LOGI(
        kTag,
        "timer alarm deferred stackBytes=%lu lifecycle=ON_DEMAND_ONE_SHOT halfDuplex=true",
        static_cast<unsigned long>(TimerAlarmWorker::kTaskStackBytes));
    if (timer_restored_ringing_) timer_alarm_pending_ = true;
    log_main_stack_hwm("after_voice_init");
#endif

    ESP_LOGI(kTag, "PRODUCT_UI ready: EC11=GPIO4/5/6 GREEN=GPIO7 RED=GPIO8");
    ESP_LOGI(
        kTag,
        "dataSource=%s catalogVersion=%d focusWrites=%s voice=%s",
        provider_.source_name(),
        data::kActivityCatalogVersion,
        provider_.focus_write_mode_name(),
#if SPARK_VOICE_ENABLED
        "DEVICE_VOICE_HTTP"
#else
        "disabled"
#endif
        );
    ESP_LOGI(kTag, "clockSource=%s", provider_.clock_source_name());

    log_main_stack_hwm("before_initial_ui_render");
    ui::screens::draw_splash(ui_.canvas());
    present_frame("SPLASH");
    log_main_stack_hwm("after_initial_ui_render");
    ESP_LOGI(kTag, "STATE SPLASH");
    vTaskDelay(pdMS_TO_TICKS(1200));

    if (!timer_restored_ringing_) {
        state_.show_home();
        prepare_focus_recovery();
    }
#if SPARK_BLE_PROVISIONING
    auto& terminal = connectivity::terminal_connectivity();
    const bool has_profiles = terminal.has_wifi_profiles();
    const bool has_token = terminal.has_device_token();
    wifi_notice_deadline_us_ = esp_timer_get_time() + kWifiNoticeDelayUs;
    device_not_paired_visible_ = !has_token;
    network_state_known_ = true;
    last_network_online_ = terminal.wifi_connected();
    provider_.set_online(last_network_online_ && has_token);
    if (!has_profiles || !has_token) {
        ESP_LOGI(
            kTag,
            "DEVICE_SETUP_REQUIRED wifiProfiles=%s deviceToken=%s autoProvisioning=true",
            has_profiles ? "present" : "absent",
            has_token ? "present" : "absent");
        if (!start_wifi_provisioning()) {
            render_full(esp_timer_get_time());
        }
    } else {
        render_full(esp_timer_get_time());
    }
#else
    render_full(esp_timer_get_time());
#endif

    log_main_stack_hwm("before_entering_main_loop");
    while (true) {
        const int64_t now_us = esp_timer_get_time();
        service_battery(now_us);
        if (state_.running()) provider_.checkpoint_focus(state_.elapsed_seconds(now_us));
#if SPARK_BLE_PROVISIONING
        if (service_wifi_provisioning(now_us)) {
            vTaskDelay(pdMS_TO_TICKS(kPollIntervalMs));
            continue;
        }
        if (service_network_notice(now_us)) {
            vTaskDelay(pdMS_TO_TICKS(kPollIntervalMs));
            continue;
        }
#endif
        if (!provisioning_ && provider_.consume_data_change()) {
            ESP_LOGI(kTag, "DATA snapshot updated source=%s", provider_.source_name());
            render_full(now_us);
        } else if (!provisioning_ && provider_.refresh_clock(now_us)) {
            render_header(now_us);
        }
        if (!provisioning_) service_periodic_sync(now_us);
        const input::Ec11Events encoder_events = encoder_.poll();
        const input::ButtonsEvents button_events = buttons_.poll();
        const bool any_input =
            encoder_events.detents != 0 || encoder_events.click || encoder_events.long_press ||
            button_events.green != input::ButtonEvent::kNone ||
            button_events.red != input::ButtonEvent::kNone;

        if (state_.screen() == AppScreen::kCompleteFeedback && any_input) {
            ESP_LOGI(kTag, "ACTION DISMISS_COMPLETE_FEEDBACK input=consumed");
            apply_update(state_.dismiss_feedback(), now_us);
            vTaskDelay(pdMS_TO_TICKS(kPollIntervalMs));
            continue;
        }

#if SPARK_VOICE_ENABLED
        // Voice cancel is the only press-edge action. It intentionally runs
        // before EC11/GREEN routing and before the next blocking RX read.
        if ((state_.screen() == AppScreen::kListening ||
             state_.screen() == AppScreen::kVoiceSending ||
             state_.screen() == AppScreen::kVoiceSpeaking) &&
            button_events.red_raw == 0) {
            const AppScreen voice_screen = state_.screen();
            const bool sending = voice_screen == AppScreen::kVoiceSending;
            const bool speaking = voice_screen == AppScreen::kVoiceSpeaking;
            ESP_LOGI(
                kTag,
                "INPUT RED_PRESS priority=%s",
                speaking ? "VOICE_PLAYBACK_CANCEL" :
                    (sending ? "VOICE_SEND_CANCEL" : "VOICE_CANCEL"));
            buttons_.consume_red_until_release();
            if (voice_screen == AppScreen::kListening &&
                (button_events.green_priority_press || button_events.green_raw == 0)) {
                ESP_LOGW(kTag, "VOICE_BUTTON_COMPETITION winner=RED loser=GREEN");
                buttons_.consume_green_until_release();
            }
            if (speaking) cancel_voice_playback(now_us);
            else if (sending) cancel_voice_sending(now_us);
            else cancel_voice_recording(now_us);
            render_full(esp_timer_get_time());
            vTaskDelay(pdMS_TO_TICKS(kPollIntervalMs));
            continue;
        }

        const VoiceButtonPriorityAction voice_button_action =
            voice_button_priority_action(
                state_.screen() == AppScreen::kListening,
                button_events.green_priority_press,
                button_events.red_raw == 0);
        if (voice_button_action == VoiceButtonPriorityAction::kSubmit) {
            ESP_LOGI(kTag, "INPUT GREEN_PRESS priority=VOICE_SUBMIT debounced=true");
            buttons_.consume_green_until_release();
            submit_voice_recording(false, now_us);
            render_full(esp_timer_get_time());
            vTaskDelay(pdMS_TO_TICKS(kPollIntervalMs));
            continue;
        }
#endif

#if SPARK_VOICE_ENABLED
        // A raw RED press wins over a network completion observed in the same
        // UI iteration. The worker result is handled only after that check.
        service_voice_worker(now_us);
        service_voice_playback(now_us);
        service_deferred_voice_start(now_us);
#endif

        if (!provisioning_) {
            process_ec11_rotation(
                encoder_events.detents,
                now_us,
                encoder_events.detent_timestamp_us);
            if (encoder_events.long_press) {
                process_ec11_long_press(now_us);
            }
            if (encoder_events.click) {
                process_ec11_click(now_us);
            }
        }
        process_button("GREEN", button_events.green, true, now_us);
        process_button(
            "RED",
            button_events.red,
            false,
            now_us);
        apply_update(state_.on_tick(now_us), now_us);
        char alarm_date[6]{};
        std::uint8_t alarm_weekday = 0U;
        std::uint8_t alarm_hour = 0U;
        std::uint8_t alarm_minute = 0U;
        std::uint32_t alarm_minute_key = 0U;
        if (parse_alarm_clock(
                render_snapshot_, alarm_date, alarm_weekday,
                alarm_hour, alarm_minute, alarm_minute_key)) {
            apply_update(
                state_.check_alarm_due(
                    alarm_date, alarm_weekday, alarm_hour,
                    alarm_minute, alarm_minute_key),
                now_us);
            apply_update(
                state_.cleanup_expired_alarms(
                    render_snapshot_.business_date,
                    alarm_hour,
                    alarm_minute),
                now_us);
        }

        if (volume_saved_until_us_ != 0 && now_us >= volume_saved_until_us_) {
            volume_saved_until_us_ = 0;
            if (state_.screen() == AppScreen::kSystemStatus) render_full(now_us);
        }
        if (brightness_saved_until_us_ != 0 && now_us >= brightness_saved_until_us_) {
            brightness_saved_until_us_ = 0;
        }

#if SPARK_VOICE_ENABLED
        service_voice_recording(esp_timer_get_time());
        render_voice_sending_frame(esp_timer_get_time());
        render_voice_speaking_frame(esp_timer_get_time());
        service_timer_alarm_audio();
#endif

        if (state_.screen() == AppScreen::kRunning) {
            render_running_timer(now_us);
        } else if (state_.screen() == AppScreen::kHome && state_.running()) {
            render_home_focus_timer(now_us);
        } else if (state_.screen() == AppScreen::kCompleteFeedback) {
            render_feedback_frame(now_us);
        } else if (state_.screen() == AppScreen::kTimer ||
                   state_.screen() == AppScreen::kTimerDetail) {
            render_timer_countdown(now_us);
        }

        vTaskDelay(pdMS_TO_TICKS(kPollIntervalMs));
    }
}

}  // namespace spark::app
