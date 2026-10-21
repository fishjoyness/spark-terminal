#pragma once

#include <cstdint>

namespace spark::input {

// Captures a complete active-low button gesture even when both GPIO edges
// occur while the UI task is blocked in a synchronous LCD transfer. Callers
// serialize ISR/task access; this class deliberately has no RTOS dependency so
// the edge and debounce rules can be covered by host tests.
class DebouncedPressLatch {
public:
    explicit constexpr DebouncedPressLatch(std::uint32_t debounce_ticks)
        : debounce_ticks_(debounce_ticks)
    {
    }

    void reset(bool pressed, std::uint32_t now)
    {
        raw_pressed_ = pressed;
        tracking_ = pressed;
        consumed_ = false;
        pending_ = false;
        press_started_ = now;
    }

    void observe(bool pressed, std::uint32_t now)
    {
        if (pressed == raw_pressed_) return;
        raw_pressed_ = pressed;
        if (pressed) {
            tracking_ = true;
            consumed_ = false;
            pending_ = false;
            press_started_ = now;
            return;
        }
        if (tracking_ && !consumed_ && elapsed(now, press_started_) >= debounce_ticks_) {
            pending_ = true;
        }
        tracking_ = false;
    }

    bool take(bool pressed, std::uint32_t now)
    {
        observe(pressed, now);
        if (tracking_ && !consumed_ &&
            elapsed(now, press_started_) >= debounce_ticks_) {
            pending_ = true;
        }
        if (!pending_) return false;
        pending_ = false;
        consumed_ = true;
        return true;
    }

    void suppress_current_gesture()
    {
        pending_ = false;
        consumed_ = true;
    }

private:
    static constexpr std::uint32_t elapsed(std::uint32_t now, std::uint32_t before)
    {
        return now - before;
    }

    std::uint32_t debounce_ticks_ = 0U;
    std::uint32_t press_started_ = 0U;
    bool raw_pressed_ = false;
    bool tracking_ = false;
    bool consumed_ = false;
    bool pending_ = false;
};

}  // namespace spark::input
