#pragma once

#include <cstddef>
#include <cstdint>

namespace spark::app {

constexpr std::size_t expected_pcm_bytes(
    std::uint32_t duration_ms,
    std::uint32_t sample_rate = 16000U,
    std::uint32_t bytes_per_sample = 2U)
{
    return static_cast<std::size_t>(duration_ms) * sample_rate * bytes_per_sample / 1000U;
}

constexpr std::uint32_t pcm_coverage_percent(
    std::size_t recorded_bytes,
    std::size_t expected_bytes)
{
    return expected_bytes == 0U
        ? 0U
        : static_cast<std::uint32_t>(recorded_bytes * 100U / expected_bytes);
}

}  // namespace spark::app
