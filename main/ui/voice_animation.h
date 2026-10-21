#pragma once

#include <cstddef>
#include <cstdint>

namespace spark::ui {

constexpr std::uint8_t scale_voice_metric(
    std::uint32_t value,
    std::uint32_t floor,
    std::uint32_t ceiling)
{
    if (value <= floor) return 0U;
    if (value >= ceiling) return 100U;
    return static_cast<std::uint8_t>(
        (value - floor) * 100U / (ceiling - floor));
}

constexpr std::uint8_t voice_level_target(std::uint32_t rms, std::uint32_t peak)
{
    const std::uint8_t rms_level = scale_voice_metric(rms, 160U, 5200U);
    const std::uint8_t peak_level = scale_voice_metric(peak, 500U, 15000U);
    const std::uint8_t level = rms_level > peak_level ? rms_level : peak_level;
    return level < 3U ? 3U : level;
}

constexpr std::uint8_t smooth_voice_level(
    std::uint8_t previous,
    std::uint32_t rms,
    std::uint32_t peak)
{
    const std::uint8_t target = voice_level_target(rms, peak);
    return target >= previous
        ? static_cast<std::uint8_t>((previous + target * 2U) / 3U)
        : static_cast<std::uint8_t>((previous * 3U + target) / 4U);
}

constexpr int voice_bar_height(
    std::uint8_t level,
    std::size_t index,
    std::uint32_t animation_ms)
{
    constexpr std::uint8_t shape[] = {35U, 52U, 72U, 90U, 100U, 90U, 72U, 52U, 35U};
    const std::size_t phase = (animation_ms / 120U) % 9U;
    const std::uint8_t weight = shape[(index + phase) % 9U];
    return 4 + static_cast<int>(level) * static_cast<int>(weight) * 56 / 10000;
}

constexpr std::uint8_t sending_dot_index(std::uint32_t animation_ms)
{
    return static_cast<std::uint8_t>((animation_ms / 180U) % 4U);
}

}  // namespace spark::ui
