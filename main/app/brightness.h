#pragma once

#include <algorithm>
#include <cstdint>

namespace spark::app {

inline constexpr std::uint8_t kMinimumBrightnessPercent = 20U;
inline constexpr std::uint8_t kMaximumBrightnessPercent = 100U;
inline constexpr std::uint8_t kDefaultBrightnessPercent = 100U;
inline constexpr std::uint8_t kBrightnessStepPercent = 10U;

constexpr bool brightness_percent_valid(std::uint8_t percent)
{
    return percent >= kMinimumBrightnessPercent &&
        percent <= kMaximumBrightnessPercent &&
        percent % kBrightnessStepPercent == 0U;
}

constexpr std::uint8_t sanitize_brightness_percent(std::uint8_t percent)
{
    return brightness_percent_valid(percent) ? percent : kDefaultBrightnessPercent;
}

class BrightnessEditor {
public:
    void begin(std::uint8_t percent)
    {
        original_ = sanitize_brightness_percent(percent);
        preview_ = original_;
    }

    bool rotate(int detents)
    {
        const int before = preview_;
        const int adjusted = std::clamp(
            before + detents * static_cast<int>(kBrightnessStepPercent),
            static_cast<int>(kMinimumBrightnessPercent),
            static_cast<int>(kMaximumBrightnessPercent));
        preview_ = static_cast<std::uint8_t>(adjusted);
        return before != adjusted;
    }

    void confirm() { original_ = preview_; }
    void cancel() { preview_ = original_; }
    std::uint8_t preview() const { return preview_; }
    std::uint8_t original() const { return original_; }

private:
    std::uint8_t original_ = kDefaultBrightnessPercent;
    std::uint8_t preview_ = kDefaultBrightnessPercent;
};

}  // namespace spark::app
