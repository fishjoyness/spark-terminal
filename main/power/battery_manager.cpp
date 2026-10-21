#include "power/battery_manager.h"

#include <algorithm>
#include <array>

#include "board_config.h"
#include "pins.h"

#include "driver/gpio.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_log.h"

namespace spark::power {
namespace {

constexpr char kTag[] = "spark_battery";
constexpr std::int64_t kSampleIntervalUs = 1000000LL;
constexpr adc_channel_t kBatteryAdcChannel = ADC_CHANNEL_1;  // ESP32-S3 GPIO2

int full_led_level(bool enabled)
{
    return enabled == spark::board::kLedFullActiveHigh ? 1 : 0;
}

}  // namespace

bool BatteryManager::init()
{
    if (!spark::board::kBatteryManagementEnabled) {
        ESP_LOGW(kTag, "BATTERY_DISABLED board=%s pcb=%s", spark::board::kBoardName,
                 spark::board::kPcbRevision);
        return true;
    }
    const gpio_config_t inputs{
        .pin_bit_mask = (1ULL << static_cast<unsigned>(pins::kChargeStatus)) |
                        (1ULL << static_cast<unsigned>(pins::kExternalPowerGood)),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    if (gpio_config(&inputs) != ESP_OK) return false;
    const gpio_config_t outputs{
        .pin_bit_mask = 1ULL << static_cast<unsigned>(pins::kLedFull),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    if (gpio_config(&outputs) != ESP_OK ||
        gpio_set_level(pins::kLedFull, full_led_level(false)) != ESP_OK) return false;

    adc_oneshot_unit_init_cfg_t unit_config{};
    unit_config.unit_id = ADC_UNIT_1;
    unit_config.ulp_mode = ADC_ULP_MODE_DISABLE;
    if (adc_oneshot_new_unit(&unit_config, &adc_unit_) != ESP_OK) return false;
    adc_oneshot_chan_cfg_t channel_config{};
    channel_config.atten = ADC_ATTEN_DB_12;
    channel_config.bitwidth = ADC_BITWIDTH_DEFAULT;
    if (adc_oneshot_config_channel(adc_unit_, kBatteryAdcChannel, &channel_config) != ESP_OK) {
        return false;
    }
    adc_cali_curve_fitting_config_t calibration_config{};
    calibration_config.unit_id = ADC_UNIT_1;
    calibration_config.chan = kBatteryAdcChannel;
    calibration_config.atten = ADC_ATTEN_DB_12;
    calibration_config.bitwidth = ADC_BITWIDTH_DEFAULT;
    if (adc_cali_create_scheme_curve_fitting(&calibration_config, &calibration_) != ESP_OK) {
        ESP_LOGE(kTag, "BATTERY_ADC calibration unavailable; voltage will not be guessed");
        return false;
    }
    initialized_ = true;
    ESP_LOGI(kTag, "BATTERY_READY adc=GPIO2 divider=2 samples=16 pgoodConfirmed=%s",
             spark::board::kPgoodHardwareConfirmed ? "true" : "false");
    return true;
}

bool BatteryManager::service(std::int64_t now_us)
{
    if (!spark::board::kBatteryManagementEnabled || !initialized_ ||
        now_us - last_sample_us_ < kSampleIntervalUs) return false;
    last_sample_us_ = now_us;
    std::array<std::uint32_t, kBatterySampleCount> samples{};
    for (auto& sample : samples) {
        int raw = 0;
        int millivolts = 0;
        if (adc_oneshot_read(adc_unit_, kBatteryAdcChannel, &raw) != ESP_OK ||
            adc_cali_raw_to_voltage(calibration_, raw, &millivolts) != ESP_OK ||
            millivolts <= 0) {
            ESP_LOGW(kTag, "BATTERY_ADC_READ_FAILED");
            return false;
        }
        sample = static_cast<std::uint32_t>(millivolts);
    }
    BatteryInputs inputs{};
    inputs.adc_pin_millivolts = filtered_pin_millivolts(samples.data(), samples.size());
    inputs.charge_signal_valid = true;
    inputs.charging_active_low = gpio_get_level(pins::kChargeStatus) == 0;
    inputs.external_power_signal_valid = spark::board::kPgoodHardwareConfirmed;
    inputs.external_power_active_low = gpio_get_level(pins::kExternalPowerGood) == 0;
    snapshot_ = evaluate_battery(inputs);
    gpio_set_level(pins::kLedFull, full_led_level(snapshot_.full_led));

    low_streak_ = snapshot_.low ? static_cast<std::uint8_t>(std::min(255, low_streak_ + 1)) : 0U;
    critical_streak_ = snapshot_.critical
        ? static_cast<std::uint8_t>(std::min(255, critical_streak_ + 1)) : 0U;
    if (low_streak_ == 5U) low_event_ = true;
    if (critical_streak_ == 10U) critical_event_ = true;
    ESP_LOGI(kTag, "BATTERY_SAMPLE mv=%lu estimate=%u state=%s external=%u low=%s critical=%s",
             static_cast<unsigned long>(snapshot_.battery_millivolts),
             static_cast<unsigned>(snapshot_.estimated_percent),
             battery_charge_state_name(snapshot_.charge_state),
             static_cast<unsigned>(snapshot_.external_power),
             snapshot_.low ? "true" : "false", snapshot_.critical ? "true" : "false");
    return true;
}

bool BatteryManager::consume_low_event()
{
    const bool value = low_event_;
    low_event_ = false;
    return value;
}

bool BatteryManager::consume_critical_event()
{
    const bool value = critical_event_;
    critical_event_ = false;
    return value;
}

}  // namespace spark::power
