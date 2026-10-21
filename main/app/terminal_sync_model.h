#pragma once

#include <cstddef>
#include <cstdint>

#include "app/terminal_snapshot.h"

namespace spark::app {

struct TerminalPlan {
    int slot_order = -1;
    char start[9]{};
    char end[9]{};
    // Backend plannedContent accepts at most 500 Unicode characters. 2049
    // bytes covers the UTF-8 worst case plus NUL without preview truncation.
    char content[2049]{};
    bool has_content = false;
};

void rebuild_business_snapshot(
    TerminalSnapshot& snapshot,
    const TerminalPlan* plans,
    std::size_t plan_count,
    int current_slot,
    std::uint32_t completed_focus_seconds,
    std::uint32_t completed_count,
    std::uint32_t streak_days,
    bool streak_days_known,
    bool statistics_known,
    std::uint32_t weekly_completed_focus_seconds,
    std::uint32_t weekly_completed_count,
    std::uint8_t weekly_elapsed_natural_days,
    bool weekly_stats_available,
    bool live,
    bool online);

// Fingerprints only data that can change a non-clock UI page. Date/time are
// intentionally excluded because LocalClock drives the lightweight header
// refresh path independently of dashboard revisions.
std::uint64_t terminal_snapshot_content_fingerprint(const TerminalSnapshot& snapshot);

// Publishes one fully-built candidate. Callers keep the previous snapshot
// untouched while network/parsing work is in progress, then invoke this once
// under their snapshot lock.
bool apply_complete_terminal_snapshot(
    TerminalSnapshot& published,
    const TerminalSnapshot& candidate,
    std::uint32_t& revision);

const char* business_data_status(const TerminalSnapshot& snapshot);

}  // namespace spark::app
