#pragma once

#include <cstdint>

namespace spark::app {

enum class VoiceButtonPriorityAction : std::uint8_t {
    kNone,
    kSubmit,
    kCancel,
};

// RED cancellation always wins a simultaneous press. This prevents a single
// UI iteration from both submitting and cancelling the same PCM generation.
constexpr VoiceButtonPriorityAction voice_button_priority_action(
    bool listening,
    bool green_debounced_press,
    bool red_raw_press)
{
    if (!listening) return VoiceButtonPriorityAction::kNone;
    if (red_raw_press) return VoiceButtonPriorityAction::kCancel;
    if (green_debounced_press) return VoiceButtonPriorityAction::kSubmit;
    return VoiceButtonPriorityAction::kNone;
}

}  // namespace spark::app
