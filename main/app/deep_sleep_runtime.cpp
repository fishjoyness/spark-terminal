#include "app/deep_sleep_runtime.h"

#include <ctime>

#include "pins.h"

#include "driver/rtc_io.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "sys/time.h"

namespace spark::app::deep_sleep_runtime {
namespace {

constexpr char kTag[] = "spark_deep_sleep";
RTC_DATA_ATTR DeepSleepRecord g_sleep_record{};

}  // namespace

bool red_wakeup_capable()
{
    return esp_sleep_is_valid_wakeup_gpio(spark::pins::kRedButton);
}

bool is_deep_sleep_wake()
{
    const esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    return cause != ESP_SLEEP_WAKEUP_UNDEFINED;
}

bool is_red_wake()
{
    return esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT1 &&
           (esp_sleep_get_ext1_wakeup_status() &
            (1ULL << static_cast<unsigned>(spark::pins::kRedButton))) != 0U;
}

const char* wake_cause_name()
{
    switch (esp_sleep_get_wakeup_cause()) {
        case ESP_SLEEP_WAKEUP_EXT0: return "EXT0";
        case ESP_SLEEP_WAKEUP_EXT1: return is_red_wake() ? "RED_GPIO8" : "EXT1";
        case ESP_SLEEP_WAKEUP_TIMER: return "RTC_TIMER";
        case ESP_SLEEP_WAKEUP_TOUCHPAD: return "TOUCHPAD";
        case ESP_SLEEP_WAKEUP_ULP: return "ULP";
        case ESP_SLEEP_WAKEUP_GPIO: return "GPIO";
        case ESP_SLEEP_WAKEUP_UART: return "UART";
        case ESP_SLEEP_WAKEUP_WIFI: return "WIFI";
        case ESP_SLEEP_WAKEUP_COCPU: return "COCPU";
        case ESP_SLEEP_WAKEUP_COCPU_TRAP_TRIG: return "COCPU_TRAP";
        case ESP_SLEEP_WAKEUP_BT: return "BT";
        case ESP_SLEEP_WAKEUP_UNDEFINED:
        case ESP_SLEEP_WAKEUP_ALL:
        default: return "POWERON_OR_RESET";
    }
}

std::int64_t current_utc_seconds()
{
    return static_cast<std::int64_t>(std::time(nullptr));
}

bool set_current_utc_seconds(std::int64_t utc_seconds)
{
    if (utc_seconds <= 0) return false;
    timeval value{};
    value.tv_sec = static_cast<time_t>(utc_seconds);
    return settimeofday(&value, nullptr) == 0;
}

DeepSleepRecord read_record()
{
    return g_sleep_record;
}

void save_record(const DeepSleepRecord& record)
{
    g_sleep_record = record;
}

void consume_record()
{
    consume_deep_sleep_record(g_sleep_record);
}

bool configure_wakeup(std::uint32_t timer_seconds)
{
    if (!red_wakeup_capable()) {
        ESP_LOGE(kTag, "RED_GPIO_WAKE_UNSUPPORTED gpio=%d",
                 static_cast<int>(spark::pins::kRedButton));
        return false;
    }
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    if (rtc_gpio_init(spark::pins::kRedButton) != ESP_OK ||
        rtc_gpio_set_direction(spark::pins::kRedButton, RTC_GPIO_MODE_INPUT_ONLY) != ESP_OK ||
        rtc_gpio_pullup_en(spark::pins::kRedButton) != ESP_OK ||
        rtc_gpio_pulldown_dis(spark::pins::kRedButton) != ESP_OK ||
        esp_sleep_enable_ext1_wakeup_io(
            1ULL << static_cast<unsigned>(spark::pins::kRedButton),
            ESP_EXT1_WAKEUP_ANY_LOW) != ESP_OK) {
        ESP_LOGE(kTag, "RED_GPIO_WAKE_CONFIG_FAILED gpio=%d",
                 static_cast<int>(spark::pins::kRedButton));
        return false;
    }
    if (timer_seconds != 0U &&
        esp_sleep_enable_timer_wakeup(
            static_cast<std::uint64_t>(timer_seconds) * 1000000ULL) != ESP_OK) {
        ESP_LOGE(kTag, "RTC_TIMER_WAKE_CONFIG_FAILED seconds=%lu",
                 static_cast<unsigned long>(timer_seconds));
        return false;
    }
    return true;
}

[[noreturn]] void enter()
{
    esp_deep_sleep_start();
    while (true) {
    }
}

}  // namespace spark::app::deep_sleep_runtime
