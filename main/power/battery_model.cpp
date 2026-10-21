#include "power/battery_model.h"

#include <algorithm>
#include <array>

namespace spark::power {

std::uint32_t filtered_pin_millivolts(
    const std::uint32_t* samples,
    std::size_t count)
{
    if (samples == nullptr || count < kBatterySampleCount) return 0U;
    std::array<std::uint32_t, kBatterySampleCount> sorted{};
    std::copy_n(samples, kBatterySampleCount, sorted.begin());
    std::sort(sorted.begin(), sorted.end());
    std::uint64_t sum = 0U;
    // Drop two samples at each edge so GPIO/Wi-Fi transients do not dominate.
    for (std::size_t index = 2U; index < sorted.size() - 2U; ++index) {
        sum += sorted[index];
    }
    return static_cast<std::uint32_t>(sum / (sorted.size() - 4U));
}

std::uint32_t battery_millivolts_from_pin(std::uint32_t pin_millivolts)
{
    return static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(pin_millivolts) * kBatteryDividerNumerator) /
        kBatteryDividerDenominator);
}

std::uint8_t estimate_battery_percent(std::uint32_t millivolts)
{
    struct Point { std::uint16_t millivolts; std::uint8_t percent; };
    // Conservative resting-voltage estimate for a single-cell Li-ion pack.
    // It is intentionally labelled as an estimate in the UI and tests.
    constexpr Point curve[] = {
        {3200, 0}, {3400, 5}, {3500, 10}, {3600, 20}, {3700, 40},
        {3800, 60}, {3900, 75}, {4000, 88}, {4100, 96}, {4200, 100},
    };
    if (millivolts <= curve[0].millivolts) return curve[0].percent;
    for (std::size_t index = 1U; index < std::size(curve); ++index) {
        if (millivolts > curve[index].millivolts) continue;
        const auto& low = curve[index - 1U];
        const auto& high = curve[index];
        const std::uint32_t span = high.millivolts - low.millivolts;
        const std::uint32_t offset = millivolts - low.millivolts;
        return static_cast<std::uint8_t>(
            low.percent + offset * (high.percent - low.percent) / span);
    }
    return 100U;
}

BatterySnapshot evaluate_battery(const BatteryInputs& inputs)
{
    BatterySnapshot result{};
    result.voltage_valid = inputs.adc_pin_millivolts != 0U;
    if (result.voltage_valid) {
        result.battery_millivolts = battery_millivolts_from_pin(inputs.adc_pin_millivolts);
        result.estimated_percent = estimate_battery_percent(result.battery_millivolts);
        result.low = result.battery_millivolts <= kBatteryLowMillivolts;
        result.critical = result.battery_millivolts <= kBatteryCriticalMillivolts;
    }
    if (inputs.external_power_signal_valid) {
        result.external_power = inputs.external_power_active_low
            ? ExternalPowerState::kPresentIdle
            : ExternalPowerState::kAbsent;
    }
    if (inputs.charge_signal_valid && inputs.charging_active_low) {
        result.charge_state = BatteryChargeState::kCharging;
    } else if (result.external_power == ExternalPowerState::kAbsent) {
        result.charge_state = BatteryChargeState::kOnBattery;
    } else if (result.external_power == ExternalPowerState::kPresentIdle) {
        // CHG_N high is not enough to claim FULL. Voltage and confirmed PGOOD
        // are both required before driving the green full indicator.
        if (result.voltage_valid && result.battery_millivolts >= kBatteryFullMillivolts) {
            result.charge_state = BatteryChargeState::kFull;
            result.full_led = true;
        } else {
            result.charge_state = BatteryChargeState::kExternalIdle;
        }
    }
    return result;
}

const char* battery_charge_state_name(BatteryChargeState state)
{
    switch (state) {
        case BatteryChargeState::kOnBattery: return "BATTERY";
        case BatteryChargeState::kCharging: return "CHARGING";
        case BatteryChargeState::kExternalIdle: return "EXTERNAL_IDLE";
        case BatteryChargeState::kFull: return "FULL";
        case BatteryChargeState::kUnknown: return "UNKNOWN";
    }
    return "UNKNOWN";
}

}  // namespace spark::power
