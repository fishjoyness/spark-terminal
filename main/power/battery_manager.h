#pragma once

#include <cstdint>

#include "power/battery_model.h"

#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_oneshot.h"

namespace spark::power {

class BatteryManager {
public:
    bool init();
    bool service(std::int64_t now_us);
    const BatterySnapshot& snapshot() const { return snapshot_; }
    bool consume_low_event();
    bool consume_critical_event();

private:
    adc_oneshot_unit_handle_t adc_unit_ = nullptr;
    adc_cali_handle_t calibration_ = nullptr;
    BatterySnapshot snapshot_{};
    std::int64_t last_sample_us_ = 0;
    std::uint8_t low_streak_ = 0U;
    std::uint8_t critical_streak_ = 0U;
    bool low_event_ = false;
    bool critical_event_ = false;
    bool initialized_ = false;
};

}  // namespace spark::power
