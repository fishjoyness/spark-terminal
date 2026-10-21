#pragma once

#include <cstdint>

#include "driver/gpio.h"
#include "esp_err.h"

#include "freertos/FreeRTOS.h"

#include "input/debounced_press_latch.h"

namespace spark::input {

enum class ButtonEvent : uint8_t {
    kNone,
    kShort,
    kLong,
};

struct ButtonsEvents {
    ButtonEvent green = ButtonEvent::kNone;
    ButtonEvent red = ButtonEvent::kNone;
    int green_raw = 1;
    int red_raw = 1;
    bool green_raw_changed = false;
    bool red_raw_changed = false;
    bool green_priority_press = false;
};

class Buttons {
public:
    Buttons(gpio_num_t green_pin, gpio_num_t red_pin);

    esp_err_t init();
    ButtonsEvents poll();
    void consume_green_until_release();
    void consume_red_until_release();

    int green_raw_level() const;
    int red_raw_level() const;

private:
    static void gpio_isr_trampoline(void* arg);
    void handle_green_edge();

    struct State {
        gpio_num_t pin = GPIO_NUM_NC;
        int last_raw = 1;
        int stable_level = 1;
        TickType_t raw_change_tick = 0;
        TickType_t press_start_tick = 0;
        bool armed = false;
        bool pressed = false;
        bool long_emitted = false;
    };

    static ButtonEvent update(State& state, TickType_t now, int raw_level);
    static void initialize_state(State& state, TickType_t now);

    State green_;
    State red_;
    DebouncedPressLatch green_press_latch_{pdMS_TO_TICKS(30)};
    portMUX_TYPE green_press_mux_ = portMUX_INITIALIZER_UNLOCKED;
    bool initialized_ = false;
};

}  // namespace spark::input
