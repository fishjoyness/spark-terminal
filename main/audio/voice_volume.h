#pragma once

#include <algorithm>
#include <cstdint>

namespace spark::audio {

inline constexpr std::uint8_t kDefaultVoiceVolumePercent = 100U;
inline constexpr std::uint8_t kRecommendedSafeVoiceVolumePercent = 100U;
inline constexpr std::uint8_t kMaximumVoiceVolumePercent = 120U;
inline constexpr std::uint8_t kVoiceVolumeStepPercent = 5U;
inline constexpr std::uint32_t kRecommendedSafeVoiceGainPerMille = 500U;
inline constexpr std::uint32_t kAbsoluteVoiceGainPerMille = 600U;

constexpr bool voice_volume_percent_valid(std::uint32_t percent)
{
    return percent <= kMaximumVoiceVolumePercent;
}

constexpr std::uint8_t sanitize_voice_volume_percent(std::uint32_t percent)
{
    return voice_volume_percent_valid(percent)
        ? static_cast<std::uint8_t>(percent)
        : kDefaultVoiceVolumePercent;
}

constexpr std::uint32_t voice_volume_gain_per_mille(std::uint32_t percent)
{
    const std::uint32_t clamped =
        percent > kMaximumVoiceVolumePercent ? kMaximumVoiceVolumePercent : percent;
    const std::uint32_t mapped = clamped * 5U;
    return mapped > kAbsoluteVoiceGainPerMille
        ? kAbsoluteVoiceGainPerMille
        : mapped;
}

constexpr bool voice_volume_is_test_range(std::uint32_t percent)
{
    return percent > kRecommendedSafeVoiceVolumePercent;
}

class VoiceVolumeEditor {
public:
    void begin(std::uint8_t current)
    {
        original_ = sanitize_voice_volume_percent(current);
        preview_ = original_;
    }

    bool rotate(int detents)
    {
        const std::uint8_t previous = preview_;
        while (detents > 0) {
            preview_ = static_cast<std::uint8_t>(std::min<unsigned>(
                kMaximumVoiceVolumePercent,
                static_cast<unsigned>(preview_) + kVoiceVolumeStepPercent));
            --detents;
        }
        while (detents < 0) {
            preview_ = preview_ >= kVoiceVolumeStepPercent
                ? static_cast<std::uint8_t>(preview_ - kVoiceVolumeStepPercent)
                : 0U;
            ++detents;
        }
        return previous != preview_;
    }

    std::uint8_t confirm()
    {
        original_ = preview_;
        return preview_;
    }

    std::uint8_t cancel()
    {
        preview_ = original_;
        return preview_;
    }

    std::uint8_t original() const { return original_; }
    std::uint8_t preview() const { return preview_; }

private:
    std::uint8_t original_ = kDefaultVoiceVolumePercent;
    std::uint8_t preview_ = kDefaultVoiceVolumePercent;
};

}  // namespace spark::audio
