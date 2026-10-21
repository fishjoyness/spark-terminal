#pragma once

#include <cstddef>
#include <cstdint>

namespace spark::power {

inline constexpr std::size_t kBatterySampleCount = 16U;
inline constexpr std::uint32_t kBatteryDividerNumerator = 2U;
inline constexpr std::uint32_t kBatteryDividerDenominator = 1U;
inline constexpr std::uint32_t kBatteryLowMillivolts = 3500U;
inline constexpr std::uint32_t kBatteryCriticalMillivolts = 3300U;
inline constexpr std::uint32_t kBatteryFullMillivolts = 4150U;

enum class ExternalPowerState : std::uint8_t {
    kUnknown,
    kAbsent,
    kPresentIdle,
};

enum class BatteryChargeState : std::uint8_t {
    kUnknown,
    kOnBattery,
    kCharging,
    kExternalIdle,
    kFull,
};

struct BatteryInputs {
    std::uint32_t adc_pin_millivolts = 0U;
    bool charge_signal_valid = false;
    bool charging_active_low = false;
    bool external_power_signal_valid = false;
    bool external_power_active_low = false;
};

struct BatterySnapshot {
    bool voltage_valid = false;
    std::uint32_t battery_millivolts = 0U;
    std::uint8_t estimated_percent = 0U;
    ExternalPowerState external_power = ExternalPowerState::kUnknown;
    BatteryChargeState charge_state = BatteryChargeState::kUnknown;
    bool low = false;
    bool critical = false;
    bool full_led = false;
};

std::uint32_t filtered_pin_millivolts(
    const std::uint32_t* samples,
    std::size_t count);
std::uint32_t battery_millivolts_from_pin(std::uint32_t pin_millivolts);
std::uint8_t estimate_battery_percent(std::uint32_t battery_millivolts);
BatterySnapshot evaluate_battery(const BatteryInputs& inputs);
const char* battery_charge_state_name(BatteryChargeState state);

}  // namespace spark::power
