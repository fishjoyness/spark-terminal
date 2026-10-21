#pragma once

#include <cstdint>

#include "driver/gpio.h"
#include "esp_err.h"

#include "freertos/FreeRTOS.h"

namespace spark::input {

struct Ec11Events {
    int detents = 0;
    int64_t detent_timestamp_us = 0;
    bool click = false;
    bool long_press = false;
};

class Ec11 {
public:
    Ec11(
        gpio_num_t phase_a,
        gpio_num_t phase_b,
        gpio_num_t button
    );

    esp_err_t init();

    Ec11Events poll();

private:
    static void gpio_isr_trampoline(void* arg);

    void handle_encoder_edge();

    uint8_t read_ab() const;

    gpio_num_t phase_a_;
    gpio_num_t phase_b_;
    gpio_num_t button_;

    // A/B 解码状态。
    volatile uint8_t previous_ab_ = 0;
    volatile int transition_accumulator_ = 0;

    // ISR 捕获到的完整档位暂存在这里，
    // poll() 再取走。
    volatile int pending_detents_ = 0;
    volatile int64_t first_pending_detent_us_ = 0;

    portMUX_TYPE encoder_mux_ =
        portMUX_INITIALIZER_UNLOCKED;

    // 按钮消抖。
    int last_raw_button_state_ = 1;
    int stable_button_state_ = 1;

    TickType_t last_button_change_tick_ = 0;
    TickType_t button_press_tick_ = 0;
    bool button_long_emitted_ = false;
    bool initialized_ = false;
};

}  // namespace spark::input
