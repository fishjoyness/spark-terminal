#pragma once

#include <cstdint>

#include "app/local_clock.h"
#include "app/snapshot_provider.h"

namespace spark::app {

class LocalFixtureProvider final : public SnapshotProvider {
public:
    LocalFixtureProvider();

    void copy_snapshot(TerminalSnapshot& output) const override;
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
    bool checkpoint_focus(uint32_t) override { return true; }
    void copy_focus_recovery(FocusRecoveryInfo& output) const override { output = {}; }
    bool resolve_focus_recovery(bool, int64_t) override { return false; }
    void request_sync(SyncTrigger trigger) override;
    void set_online(bool online) override;

private:
    LocalClock clock_;
    TerminalSnapshot snapshot_;
};

}  // namespace spark::app
