#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "app/local_clock.h"
#include "app/focus_outbox_model.h"
#include "app/snapshot_provider.h"
#include "app/terminal_sync_model.h"

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

namespace spark::network {

// Event-driven device-v1 integration. Wi-Fi and pairing are owned by
// TerminalConnectivity; this provider turns authenticated dashboard/focus
// responses into cached UI snapshots. The UI may request a lightweight
// conditional dashboard GET while a dashboard page is visible.
class DeviceApiProvider final : public app::SnapshotProvider {
public:
    DeviceApiProvider();

    bool start();

    void copy_snapshot(app::TerminalSnapshot& output) const override;
    bool refresh_clock(int64_t monotonic_us) override;
    std::int64_t utc_seconds_at(std::int64_t monotonic_us) const override;
    bool consume_data_change() override;
    bool sync_in_progress() const override;
    const char* clock_source_name() const override;
    const char* source_name() const override;
    bool focus_commands_enabled() const override;
    const char* focus_write_mode_name() const override;
    bool begin_focus(
        const char* subject_code,
        const char* activity_code,
        int64_t now_us) override;
    bool finish_focus(uint32_t duration_seconds, int64_t now_us) override;
    bool checkpoint_focus(uint32_t duration_seconds) override;
    void copy_focus_recovery(app::FocusRecoveryInfo& output) const override;
    bool resolve_focus_recovery(bool resume, int64_t now_us) override;
    void request_sync(app::SyncTrigger trigger) override;
    void set_online(bool online) override;

    // Public only so the translation-unit parser can build a fully validated
    // temporary response before any shared live state is replaced.
    using ApiPlan = app::TerminalPlan;

private:
    static constexpr std::size_t kPlanCount = 12;
    struct Settings {
        char base_url[192]{};
        char device_token[193]{};
    };

    struct CachedState {
        std::uint32_t magic = 0U;
        std::uint32_t version = 0U;
        app::TerminalSnapshot snapshot{};
        ApiPlan plans[kPlanCount]{};
        char plans_version[40]{};
        int current_slot = 0;
        std::uint32_t completed_focus_seconds = 0U;
        std::uint32_t completed_count = 0U;
        std::uint32_t streak_days = 0U;
        bool streak_days_known = false;
        std::uint32_t weekly_completed_focus_seconds = 0U;
        std::uint32_t weekly_completed_count = 0U;
        std::uint8_t weekly_elapsed_natural_days = 0U;
        bool weekly_stats_available = false;
        std::uint32_t checksum = 0U;
    };

    static void task_entry(void* context);

    [[noreturn]] void task_loop();
    bool load_settings();
    bool load_cache();
    void save_cache();
    bool allocate_sequence(std::uint64_t& sequence);
    bool load_focus_outbox();
    bool save_focus_outbox_locked();
    bool process_focus_outbox(char* response, std::size_t capacity);
    bool process_focus_start(
        const app::FocusOutboxRecord& record,
        char* response,
        std::size_t capacity);
    bool process_focus_complete(
        const app::FocusOutboxRecord& record,
        char* response,
        std::size_t capacity);
    bool apply_focus_response(
        const char* json,
        std::size_t length,
        const char* request_id,
        std::uint64_t sequence_value,
        bool complete,
        const char* expected_status,
        std::uint64_t& focus_id,
        int& version);
    bool fetch_bootstrap(char* response, std::size_t capacity);
    bool fetch_dashboard(char* response, std::size_t capacity);
    bool apply_bootstrap(const char* json, std::size_t length, const char* etag);
    bool apply_dashboard(
        const char* json,
        std::size_t length,
        const char* etag,
        bool& plans_changed);
    bool http_get(
        const char* path,
        const char* if_none_match,
        char* response,
        std::size_t capacity,
        std::size_t& length,
        int& status,
        char* etag,
        std::size_t etag_capacity);
    bool http_post_json(
        const char* path,
        const char* json_body,
        char* response,
        std::size_t capacity,
        std::size_t& length,
        int& status);
    void rebuild_snapshot_locked();
    void mark_sync_failure(app::SyncFailure failure);
    void mark_transport_offline();
    void mark_live();

    mutable SemaphoreHandle_t mutex_ = nullptr;
    TaskHandle_t task_ = nullptr;
    app::FocusOutboxData focus_outbox_{};
    bool focus_outbox_ready_ = false;
    bool focus_recovery_pending_ = false;
    std::uint32_t focus_retry_delay_ms_ = 5000U;
    app::LocalClock clock_;
    app::TerminalSnapshot snapshot_{};
    Settings settings_{};
    ApiPlan plans_[kPlanCount]{};
    char plans_version_[40]{};
    char etag_[80]{};
    uint32_t revision_ = 1;
    uint32_t consumed_revision_ = 0;
    int current_slot_ = 0;
    uint32_t completed_focus_seconds_ = 0;
    uint32_t completed_count_ = 0;
    uint32_t streak_days_ = 0;
    bool streak_days_known_ = false;
    uint32_t weekly_completed_focus_seconds_ = 0;
    uint32_t weekly_completed_count_ = 0;
    uint8_t weekly_elapsed_natural_days_ = 0;
    bool weekly_stats_available_ = false;
    bool bootstrap_loaded_ = false;
    bool live_ = false;
    bool online_ = false;
    std::atomic_bool sync_in_progress_{false};
    std::uint64_t active_focus_id_ = 0U;
    int active_focus_version_ = 0;
};

}  // namespace spark::network
