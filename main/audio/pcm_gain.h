#pragma once

#include <cstdint>

namespace spark::audio {

inline std::int16_t apply_pcm_gain_per_mille(
    std::int16_t sample,
    std::uint32_t gain_per_mille)
{
    const std::uint32_t clamped = gain_per_mille > 1000U ? 1000U : gain_per_mille;
    const std::int32_t scaled =
        static_cast<std::int32_t>(sample) * static_cast<std::int32_t>(clamped) / 1000;
    return static_cast<std::int16_t>(scaled);
}

inline std::int16_t apply_pcm_gain_percent(
    std::int16_t sample,
    std::uint32_t gain_percent)
{
    return apply_pcm_gain_per_mille(sample, gain_percent * 10U);
}

}  // namespace spark::audio
