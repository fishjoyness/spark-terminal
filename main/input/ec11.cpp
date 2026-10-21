#include "input/ec11.h"

#include "esp_err.h"
#include "esp_timer.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace spark::input {
namespace {

// 一个普通 EC11 机械档位先按 4 个 Gray-code
// 有效边沿处理。
// 后面实机如果“一格对应关系”不同，再改成 2。
constexpr int kTransitionsPerDetent = 4;

// 按钮消抖使用真实 RTOS tick 计时。
// 当前 CONFIG_FREERTOS_HZ=100：
// 1 tick = 10 ms。
// 所以 30 ms = 3 ticks。
constexpr TickType_t kButtonDebounceTicks =
    pdMS_TO_TICKS(30);
constexpr TickType_t kButtonLongPressTicks = pdMS_TO_TICKS(2000);


// previous AB << 2 | current AB
//
// 正交编码有效状态转换表。
//
// GPIO4=A、GPIO5=B 的量产接线在真机上实测为：物理顺时针产生下面
// 的正向累计值。统一输入层约定，正 detent 永远表示物理 CW，负 detent
// 永远表示物理 CCW；业务状态机因此可以直接用正值前进、负值后退。
constexpr int8_t kQuadratureTransition[16] = {
     0,  1, -1,  0,
    -1,  0,  0,  1,
     1,  0,  0, -1,
     0, -1,  1,  0,
};

}  // namespace


Ec11::Ec11(
    gpio_num_t phase_a,
    gpio_num_t phase_b,
    gpio_num_t button
)
    : phase_a_(phase_a),
      phase_b_(phase_b),
      button_(button)
{
}


// ============================================================================
// 初始化
// ============================================================================

esp_err_t Ec11::init()
{
    // ------------------------------------------------------------------------
    // A / B
    //
    // 输入 + 内部上拉 + 任意边沿中断。
    // ------------------------------------------------------------------------

    gpio_config_t encoder_config{};

    encoder_config.pin_bit_mask =
        (1ULL << phase_a_) |
        (1ULL << phase_b_);

    encoder_config.mode =
        GPIO_MODE_INPUT;

    encoder_config.pull_up_en =
        GPIO_PULLUP_ENABLE;

    encoder_config.pull_down_en =
        GPIO_PULLDOWN_DISABLE;

    encoder_config.intr_type =
        GPIO_INTR_ANYEDGE;

    esp_err_t result =
        gpio_config(&encoder_config);

    if (result != ESP_OK) {
        return result;
    }


    // ------------------------------------------------------------------------
    // Button C
    //
    // 按钮不需要高速 ISR。
    // 继续由 poll() 每 10 ms 读取即可。
    // ------------------------------------------------------------------------

    gpio_config_t button_config{};

    button_config.pin_bit_mask =
        (1ULL << button_);

    button_config.mode =
        GPIO_MODE_INPUT;

    button_config.pull_up_en =
        GPIO_PULLUP_ENABLE;

    button_config.pull_down_en =
        GPIO_PULLDOWN_DISABLE;

    button_config.intr_type =
        GPIO_INTR_DISABLE;

    result =
        gpio_config(&button_config);

    if (result != ESP_OK) {
        return result;
    }


    // ------------------------------------------------------------------------
    // 保存初始状态
    // ------------------------------------------------------------------------

    previous_ab_ =
        read_ab();

    transition_accumulator_ =
        0;

    pending_detents_ =
        0;
    first_pending_detent_us_ = 0;


    last_raw_button_state_ =
        gpio_get_level(button_);

    stable_button_state_ =
        last_raw_button_state_;

    last_button_change_tick_ =
        xTaskGetTickCount();


    // ------------------------------------------------------------------------
    // 安装 GPIO ISR service
    // ------------------------------------------------------------------------

    result =
        gpio_install_isr_service(0);

    // 如果其他模块之前已经安装过 ISR service，
    // ESP_ERR_INVALID_STATE 可以接受。
    if (
        result != ESP_OK &&
        result != ESP_ERR_INVALID_STATE
    ) {
        return result;
    }


    // A 相 ISR
    result =
        gpio_isr_handler_add(
            phase_a_,
            &Ec11::gpio_isr_trampoline,
            this
        );

    if (result != ESP_OK) {
        return result;
    }


    // B 相 ISR
    result =
        gpio_isr_handler_add(
            phase_b_,
            &Ec11::gpio_isr_trampoline,
            this
        );

    if (result != ESP_OK) {

        gpio_isr_handler_remove(
            phase_a_
        );

        return result;
    }


    initialized_ =
        true;

    return ESP_OK;
}


// ============================================================================
// GPIO ISR
// ============================================================================

void Ec11::gpio_isr_trampoline(void* arg)
{
    auto* self =
        static_cast<Ec11*>(arg);

    if (self != nullptr) {
        self->handle_encoder_edge();
    }
}


// ============================================================================
// A/B 边沿处理
//
// 这里运行在 GPIO ISR。
// ============================================================================

void Ec11::handle_encoder_edge()
{
    const uint8_t current_ab =
        read_ab();


    portENTER_CRITICAL_ISR(
        &encoder_mux_
    );


    if (current_ab != previous_ab_) {

        const uint8_t transition =
            static_cast<uint8_t>(
                (previous_ab_ << 2U) |
                current_ab
            );


        // 11 -> 00 或 00 -> 11 这种对角跳变
        // 不属于正常 Gray-code 单边沿变化。
        if (
            (previous_ab_ ^ current_ab) ==
            0x03U
        ) {

            transition_accumulator_ =
                0;
        }

        else {

            transition_accumulator_ +=
                kQuadratureTransition[
                    transition
                ];


            // --------------------------------------------------------------
            // 一个完整 CW 档位
            // --------------------------------------------------------------

            if (
                transition_accumulator_ >=
                kTransitionsPerDetent
            ) {

                if (pending_detents_ == 0) {
                    first_pending_detent_us_ = esp_timer_get_time();
                }

                ++pending_detents_;

                transition_accumulator_ =
                    0;
            }


            // --------------------------------------------------------------
            // 一个完整 CCW 档位
            // --------------------------------------------------------------

            else if (
                transition_accumulator_ <=
                -kTransitionsPerDetent
            ) {

                if (pending_detents_ == 0) {
                    first_pending_detent_us_ = esp_timer_get_time();
                }

                --pending_detents_;

                transition_accumulator_ =
                    0;
            }
        }


        previous_ab_ =
            current_ab;
    }


    portEXIT_CRITICAL_ISR(
        &encoder_mux_
    );
}


// ============================================================================
// poll
//
// A/B 已经由 ISR 捕获。
// 这里仅：
// 1. 取出累计旋转事件
// 2. 检查按钮
// ============================================================================

Ec11Events Ec11::poll()
{
    Ec11Events events{};

    if (!initialized_) {
        return events;
    }


    // ------------------------------------------------------------------------
    // 读取 ISR 累积的旋转档位
    // ------------------------------------------------------------------------

    portENTER_CRITICAL(
        &encoder_mux_
    );

    events.detents =
        pending_detents_;

    events.detent_timestamp_us =
        first_pending_detent_us_;

    pending_detents_ =
        0;

    first_pending_detent_us_ =
        0;

    portEXIT_CRITICAL(
        &encoder_mux_
    );


    // ------------------------------------------------------------------------
    // Button
    // ------------------------------------------------------------------------

    const int raw_button_state =
        gpio_get_level(button_);

    const TickType_t now =
        xTaskGetTickCount();


    // 原始电平发生变化。
    if (
        raw_button_state !=
        last_raw_button_state_
    ) {

        last_raw_button_state_ =
            raw_button_state;

        last_button_change_tick_ =
            now;
    }


    // 电平已经持续稳定。
    else if (
        raw_button_state !=
            stable_button_state_
    ) {

        const TickType_t stable_ticks =
            now -
            last_button_change_tick_;


        if (
            stable_ticks >=
            kButtonDebounceTicks
        ) {

            stable_button_state_ =
                raw_button_state;


            // 内部上拉：
            //
            // HIGH = 松开
            // LOW  = 按下
            //
            if (stable_button_state_ == 0) {
                button_press_tick_ = now;
                button_long_emitted_ = false;
            } else if (!button_long_emitted_) {
                events.click = true;
            }
        }
    }

    if (stable_button_state_ == 0 && !button_long_emitted_ &&
        now - button_press_tick_ >= kButtonLongPressTicks) {
        button_long_emitted_ = true;
        events.long_press = true;
    }


    return events;
}


// ============================================================================
// 读取 AB 两相
// ============================================================================

uint8_t Ec11::read_ab() const
{
    const uint8_t a =
        static_cast<uint8_t>(
            gpio_get_level(
                phase_a_
            )
        );

    const uint8_t b =
        static_cast<uint8_t>(
            gpio_get_level(
                phase_b_
            )
        );


    return static_cast<uint8_t>(
        (a << 1U) |
        b
    );
}

}  // namespace spark::input
