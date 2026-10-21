#pragma once

#include <cstdint>

#include "app/terminal_snapshot.h"

namespace spark::app {

struct FocusRecoveryInfo {
    bool required = false;
    char activity_code[65]{};
    std::uint32_t checkpoint_seconds = 0U;
};

enum class SyncTrigger : uint8_t {
    kStartup,
    kConnectivityRestored,
    kPageEnter,
    kFocusChanged,
    kVoiceCompleted,
    kPeriodic,
};

class SnapshotProvider {
public:
    virtual ~SnapshotProvider() = default;

    virtual void copy_snapshot(TerminalSnapshot& output) const = 0;
    virtual bool refresh_clock(int64_t monotonic_us) = 0;
    virtual std::int64_t utc_seconds_at(std::int64_t monotonic_us) const = 0;
    virtual bool consume_data_change() = 0;
    virtual bool sync_in_progress() const = 0;
    virtual const char* clock_source_name() const = 0;
    virtual const char* source_name() const = 0;

    // Product providers expose whether page-local START/COMPLETE can be sent
    // without blocking the UI task.
    virtual bool focus_commands_enabled() const = 0;
    virtual const char* focus_write_mode_name() const = 0;
    virtual bool begin_focus(
        const char* subject_code,
        const char* activity_code,
        int64_t now_us) = 0;
    virtual bool finish_focus(uint32_t duration_seconds, int64_t now_us) = 0;
    virtual bool checkpoint_focus(uint32_t duration_seconds) = 0;
    virtual void copy_focus_recovery(FocusRecoveryInfo& output) const = 0;
    virtual bool resolve_focus_recovery(bool resume, int64_t now_us) = 0;
    virtual void request_sync(SyncTrigger trigger) = 0;
    virtual void set_online(bool online) = 0;
};

}  // namespace spark::app
