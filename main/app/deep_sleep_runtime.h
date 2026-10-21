#pragma once

#include <cstdint>

#include "app/deep_sleep_model.h"

namespace spark::app::deep_sleep_runtime {

bool red_wakeup_capable();
bool is_deep_sleep_wake();
bool is_red_wake();
const char* wake_cause_name();
std::int64_t current_utc_seconds();
bool set_current_utc_seconds(std::int64_t utc_seconds);
DeepSleepRecord read_record();
void save_record(const DeepSleepRecord& record);
void consume_record();
bool configure_wakeup(std::uint32_t timer_seconds);
[[noreturn]] void enter();

}  // namespace spark::app::deep_sleep_runtime
