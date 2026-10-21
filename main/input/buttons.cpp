#include "input/buttons.h"

#include "driver/gpio.h"

namespace spark::input {
namespace {

constexpr TickType_t kDebounceTicks = pdMS_TO_TICKS(30);
constexpr TickType_t kLongPressTicks = pdMS_TO_TICKS(3000);
constexpr int kReleasedLevel = 1;
constexpr int kPressedLevel = 0;

}  // namespace

Buttons::Buttons(gpio_num_t green_pin, gpio_num_t red_pin)
{
    green_.pin = green_pin;
    red_.pin = red_pin;
}

esp_err_t Buttons::init()
{
    gpio_config_t config{};
    config.pin_bit_mask = (1ULL << green_.pin) | (1ULL << red_.pin);
    config.mode = GPIO_MODE_INPUT;
    config.pull_up_en = GPIO_PULLUP_ENABLE;
    config.pull_down_en = GPIO_PULLDOWN_DISABLE;
    config.intr_type = GPIO_INTR_DISABLE;

    const esp_err_t result = gpio_config(&config);
    if (result != ESP_OK) {
        return result;
    }

    const TickType_t now = xTaskGetTickCount();
    initialize_state(green_, now);
    initialize_state(red_, now);
    green_press_latch_.reset(
        gpio_get_level(green_.pin) == kPressedLevel,
        static_cast<std::uint32_t>(now));

    esp_err_t isr_error = gpio_install_isr_service(0);
    if (isr_error != ESP_OK && isr_error != ESP_ERR_INVALID_STATE) {
        return isr_error;
    }
    isr_error = gpio_set_intr_type(green_.pin, GPIO_INTR_ANYEDGE);
    if (isr_error != ESP_OK) return isr_error;
    isr_error = gpio_isr_handler_add(green_.pin, &Buttons::gpio_isr_trampoline, this);
    if (isr_error != ESP_OK) {
        gpio_set_intr_type(green_.pin, GPIO_INTR_DISABLE);
        return isr_error;
    }
    initialized_ = true;
    return ESP_OK;
}

void Buttons::gpio_isr_trampoline(void* arg)
{
    auto* self = static_cast<Buttons*>(arg);
    if (self != nullptr) self->handle_green_edge();
}

void Buttons::handle_green_edge()
{
    const bool pressed = gpio_get_level(green_.pin) == kPressedLevel;
    const std::uint32_t now = static_cast<std::uint32_t>(xTaskGetTickCountFromISR());
    portENTER_CRITICAL_ISR(&green_press_mux_);
    green_press_latch_.observe(pressed, now);
    portEXIT_CRITICAL_ISR(&green_press_mux_);
}

void Buttons::initialize_state(State& state, TickType_t now)
{
    const int raw = gpio_get_level(state.pin);
    state.last_raw = raw;
    state.stable_level = raw;
    state.raw_change_tick = now;
    state.press_start_tick = now;
    state.pressed = false;
    state.long_emitted = false;

    // A button held during boot is deliberately disarmed. It must first reach
    // a debounced released state before any SHORT or LONG can be emitted.
    state.armed = raw == kReleasedLevel;
}

ButtonEvent Buttons::update(State& state, TickType_t now, int raw_level)
{
    if (raw_level != state.last_raw) {
        state.last_raw = raw_level;
        state.raw_change_tick = now;
    }

    if (raw_level != state.stable_level &&
        now - state.raw_change_tick >= kDebounceTicks) {
        state.stable_level = raw_level;

        if (!state.armed) {
            if (state.stable_level == kReleasedLevel) {
                state.armed = true;
                state.pressed = false;
                state.long_emitted = false;
            }
            return ButtonEvent::kNone;
        }

        if (state.stable_level == kPressedLevel) {
            state.pressed = true;
            state.press_start_tick = now;
            state.long_emitted = false;
        } else if (state.pressed) {
            state.pressed = false;
            if (!state.long_emitted) {
                return ButtonEvent::kShort;
            }
            state.long_emitted = false;
        }
    }

    if (state.armed && state.pressed && !state.long_emitted &&
        state.stable_level == kPressedLevel &&
        now - state.press_start_tick >= kLongPressTicks) {
        state.long_emitted = true;
        return ButtonEvent::kLong;
    }

    return ButtonEvent::kNone;
}

ButtonsEvents Buttons::poll()
{
    ButtonsEvents events{};
    events.green_raw = gpio_get_level(green_.pin);
    events.red_raw = gpio_get_level(red_.pin);

    if (!initialized_) {
        return events;
    }

    events.green_raw_changed = events.green_raw != green_.last_raw;
    events.red_raw_changed = events.red_raw != red_.last_raw;

    const TickType_t now = xTaskGetTickCount();
    portENTER_CRITICAL(&green_press_mux_);
    events.green_priority_press = green_press_latch_.take(
        events.green_raw == kPressedLevel,
        static_cast<std::uint32_t>(now));
    portEXIT_CRITICAL(&green_press_mux_);
    events.green = update(green_, now, events.green_raw);
    events.red = update(red_, now, events.red_raw);
    return events;
}

void Buttons::consume_green_until_release()
{
    // The priority voice-submit path consumes the debounced press before the
    // ordinary SHORT-on-release state machine. Disarm both representations of
    // this gesture so release cannot submit again or start a new recording.
    green_.last_raw = kPressedLevel;
    green_.stable_level = kPressedLevel;
    green_.raw_change_tick = xTaskGetTickCount();
    green_.armed = false;
    green_.pressed = false;
    green_.long_emitted = false;
    portENTER_CRITICAL(&green_press_mux_);
    green_press_latch_.suppress_current_gesture();
    portEXIT_CRITICAL(&green_press_mux_);
}

void Buttons::consume_red_until_release()
{
    // Voice cancel reacts to the raw press edge before the normal debouncer
    // can finish the gesture. Disarm that same gesture so its later debounced
    // release cannot surface as a second RED_SHORT event on HOME.
    red_.last_raw = kPressedLevel;
    red_.stable_level = kPressedLevel;
    red_.raw_change_tick = xTaskGetTickCount();
    red_.armed = false;
    red_.pressed = false;
    red_.long_emitted = false;
}

int Buttons::green_raw_level() const
{
    return gpio_get_level(green_.pin);
}

int Buttons::red_raw_level() const
{
    return gpio_get_level(red_.pin);
}

}  // namespace spark::input
