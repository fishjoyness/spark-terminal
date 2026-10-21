#pragma once

#include <array>
#include <cstdint>

#include "app/app_state.h"
#include "app/snapshot_provider.h"
#include "app/voice_volume_store.h"
#include "app/brightness_store.h"
#include "app/timer_store.h"
#include "app/alarm_store.h"
#include "app/deep_sleep_model.h"
#include "power/battery_manager.h"
#include "input/buttons.h"
#include "input/ec11.h"
#include "ui/ui.h"
#include "ui/ui_types.h"
#include "ui/text_viewport.h"
#include "ui/screens/screens.h"

#include "esp_err.h"

#if SPARK_BLE_PROVISIONING
#include "connectivity/terminal_connectivity.h"
#endif

#if SPARK_VOICE_ENABLED
#include "app/voice_recorder.h"
#include "app/voice_playback.h"
#include "app/timer_alarm.h"
#include "network/device_voice_client.h"
#include "network/http_request_gate.h"
#endif

namespace spark::app {

class LocalApp {
public:
    LocalApp(ui::Ui& ui, SnapshotProvider& provider);
    [[noreturn]] void run();

private:
    void process_ec11_rotation(
        int detents,
        int64_t now_us,
        int64_t captured_input_us);
    void process_ec11_click(int64_t now_us);
    void process_ec11_long_press(int64_t now_us);
    void process_button(
        const char* name,
        input::ButtonEvent event,
        bool green,
        int64_t now_us);
    void apply_update(AppUpdate update, int64_t now_us);
    bool present_frame(const char* phase);
    bool present_region(ui::Rect region, const char* phase);
    void render_full(int64_t now_us);
    void render_header(int64_t now_us);
    void service_periodic_sync(int64_t now_us);
    void render_running_timer(int64_t now_us);
    void render_timer_countdown(int64_t now_us);
    void render_home_focus_timer(int64_t now_us);
    void render_feedback_frame(int64_t now_us);
#if SPARK_BLE_PROVISIONING
    bool start_wifi_provisioning();
    bool service_wifi_provisioning(int64_t now_us);
    bool service_network_notice(int64_t now_us);
#endif
#if SPARK_VOICE_ENABLED
    void start_voice_recording(int64_t now_us);
    void submit_voice_recording(bool max_duration, int64_t now_us);
    void cancel_voice_recording(int64_t now_us);
    void cancel_voice_sending(int64_t now_us);
    void cancel_voice_playback(int64_t now_us);
    void fail_voice_recording(
        VoiceCaptureError error,
        esp_err_t esp_error,
        int64_t now_us);
    void fail_voice_request(network::VoiceRequestError error, int64_t now_us);
    void service_voice_recording(int64_t now_us);
    void service_voice_worker(int64_t now_us);
    void service_voice_playback(int64_t now_us);
    void service_deferred_voice_start(int64_t now_us);
    void release_voice_capture_http_reservation(const char* stage);
    void render_voice_activity(int64_t now_us);
    void render_voice_sending_frame(int64_t now_us);
    void render_voice_speaking_frame(int64_t now_us);
    void preempt_voice_for_timer_alarm(int64_t now_us, AppScreen interrupted_screen);
    void service_timer_alarm_audio();
    void stop_timer_alarm_audio();
    void clear_voice_response_text();
    bool copy_voice_response_text(const char* text);
    void log_voice_text_layout() const;
    void update_voice_text_progress(int64_t now_us);
    void force_complete_voice_text();
    void enter_voice_result(int64_t now_us);
    bool execute_voice_device_command(
        const network::VoiceDeviceCommand& command,
        int64_t now_us);
    void finish_voice_device_command(int64_t now_us);
    ui::VoicePageModel make_voice_response_page(
        ui::VoiceState voice_state,
        int64_t now_us);
#endif
    ui::DemoModel make_ui_model(uint32_t elapsed_seconds, int64_t now_us);
    void prepare_menu_items();
    enum class DeepSleepRequestSource : std::uint8_t {
        kRed,
        kVoice,
    };
    DeepSleepPlanInput deep_sleep_plan_input(std::int64_t now_us);
    bool queue_voice_deep_sleep(std::int64_t now_us);
    bool enter_deep_sleep_now(DeepSleepRequestSource source, std::int64_t now_us);
    void show_deep_sleep_rejection(
        DeepSleepRejectReason reason,
        bool voice_request,
        std::int64_t now_us);
    void guard_red_wake_release();
    void prepare_focus_recovery();
    void handle_focus_recovery(bool resume, std::int64_t now_us);
    const char* focus_label_for_code(const char* activity_code) const;
    void service_battery(std::int64_t now_us);

    struct RootNavLatencyTrace {
        bool active = false;
        bool sync_in_progress = false;
        int64_t input_us = 0;
        int64_t state_changed_us = 0;
    };

    ui::Ui& ui_;
    SnapshotProvider& provider_;
    TerminalSnapshot render_snapshot_{};
    input::Ec11 encoder_;
    input::Buttons buttons_;
    AppState state_;
    RootNavLatencyTrace root_nav_latency_{};
    VoiceVolumeStore voice_volume_store_{};
    BrightnessStore brightness_store_{};
    TimerStore timer_store_{};
    AlarmStore alarm_store_{};
    power::BatteryManager battery_{};
    FocusRecoveryInfo focus_recovery_{};
    char recovery_elapsed_text_[16]{};
    char battery_text_[16]{};
    std::array<ui::MenuItem, 5> subject_items_{};
    std::array<ui::MenuItem, 4> activity_items_{};
    std::array<ui::ScheduleItem, kMaximumScheduleItems> schedule_items_{};
    char elapsed_text_[16]{};
    char total_duration_text_[32]{};
    char completed_count_text_[16]{};
    char streak_days_text_[16]{};
    char schedule_range_text_[24]{};
    uint32_t last_timer_second_ = UINT32_MAX;
    uint32_t last_home_focus_log_second_ = UINT32_MAX;
    uint32_t last_focus_reconcile_revision_ = UINT32_MAX;
    std::uint64_t reconciled_active_focus_id_ = 0U;
    uint32_t last_timer_remaining_second_ = UINT32_MAX;
    int64_t last_feedback_frame_us_ = 0;
    int64_t last_dashboard_poll_us_ = 0;
    int64_t volume_saved_until_us_ = 0;
    int64_t brightness_saved_until_us_ = 0;
#if SPARK_BLE_PROVISIONING
    static constexpr std::size_t kMaximumWifiUiItems =
        connectivity::kMaximumSavedWifiProfiles +
        connectivity::kMaximumScannedWifiNetworks + 1U;
    std::array<ui::screens::WifiSettingsItem, kMaximumWifiUiItems> wifi_ui_items_{};
    std::array<std::array<char, 33>, kMaximumWifiUiItems> wifi_ui_ssids_{};
    connectivity::WifiUiSnapshot wifi_ui_snapshot_{};
    bool wifi_scan_started_ = false;
    char wifi_status_text_[48]{};
#endif
    bool provisioning_ = false;
    bool device_not_paired_visible_ = false;
    bool no_wifi_visible_ = false;
    bool network_state_known_ = false;
    bool last_network_online_ = false;
    int64_t wifi_notice_deadline_us_ = 0;
    char provisioning_device_name_[24]{};
    char provisioning_code_[8]{};
    const char* voice_error_detail_ = "NETWORK";
#if SPARK_VOICE_ENABLED
    enum class VoiceCommandTarget : std::uint8_t {
        kNone,
        kHome,
        kHomeFocus,
        kTimer,
        kAlarm,
        kDeepSleep,
    };
    VoiceRecorder voice_recorder_;
    network::VoiceRequestWorker voice_worker_;
    VoicePlaybackWorker voice_playback_;
    TimerAlarmWorker timer_alarm_;
    VoiceRecordingSummary voice_summary_{};
    char voice_elapsed_text_[16]{};
    char* voice_response_text_ = nullptr;
    std::size_t voice_response_received_bytes_ = 0U;
    std::size_t voice_response_stored_bytes_ = 0U;
    std::size_t voice_response_codepoints_ = 0U;
    bool voice_response_truncated_ = false;
    ui::VoiceTextVisibility voice_text_visibility_{};
    std::uint8_t voice_text_progress_checkpoint_ = 25U;
    uint32_t last_voice_second_ = UINT32_MAX;
    uint8_t smoothed_voice_level_ = 0U;
    int64_t voice_listening_started_us_ = 0;
    int64_t voice_sending_started_us_ = 0;
    int64_t voice_speaking_started_us_ = 0;
    uint32_t voice_playback_duration_ms_ = 0U;
    int64_t last_voice_animation_frame_us_ = 0;
    uint32_t voice_generation_counter_ = 0U;
    uint32_t active_voice_generation_ = 0U;
    uint32_t active_playback_generation_ = 0U;
    bool voice_record_start_pending_ = false;
    int64_t voice_record_start_requested_us_ = 0;
    network::HttpRequestReservation voice_capture_http_reservation_;
    bool voice_worker_ready_ = false;
    bool timer_alarm_pending_ = false;
    VoiceCommandTarget voice_command_target_ = VoiceCommandTarget::kNone;
    bool pending_deep_sleep_ = false;
    char active_response_id_[37]{};
#endif
    bool timer_restored_ringing_ = false;
};

}  // namespace spark::app
