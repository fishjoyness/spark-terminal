#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace spark::audio {

struct PcmStats {
    std::size_t sample_count = 0U;
    std::uint32_t rms = 0U;
    std::uint32_t peak = 0U;
    std::uint32_t non_zero_percent_x100 = 0U;
    std::uint32_t saturated_percent_x100 = 0U;
};

inline std::uint32_t percent_x100(std::size_t count, std::size_t total)
{
    return total == 0U
        ? 0U
        : static_cast<std::uint32_t>(
              (static_cast<std::uint64_t>(count) * 10000U) / total);
}

inline PcmStats calculate_pcm_stats(
    const std::int16_t* samples,
    std::size_t sample_count)
{
    PcmStats stats{};
    stats.sample_count = sample_count;
    if (samples == nullptr || sample_count == 0U) return stats;

    std::uint64_t sum_squares = 0U;
    std::size_t non_zero_count = 0U;
    std::size_t saturated_count = 0U;
    for (std::size_t index = 0U; index < sample_count; ++index) {
        const std::int32_t sample = samples[index];
        const std::uint32_t magnitude = sample < 0
            ? static_cast<std::uint32_t>(-sample)
            : static_cast<std::uint32_t>(sample);
        if (magnitude != 0U) ++non_zero_count;
        if (sample == std::numeric_limits<std::int16_t>::min() ||
            sample == std::numeric_limits<std::int16_t>::max()) {
            ++saturated_count;
        }
        if (magnitude > stats.peak) stats.peak = magnitude;
        sum_squares += static_cast<std::uint64_t>(magnitude) * magnitude;
    }

    stats.rms = static_cast<std::uint32_t>(
        std::sqrt(static_cast<double>(sum_squares) /
                  static_cast<double>(sample_count)) +
        0.5);
    stats.non_zero_percent_x100 = percent_x100(non_zero_count, sample_count);
    stats.saturated_percent_x100 = percent_x100(saturated_count, sample_count);
    return stats;
}

}  // namespace spark::audio
