#pragma once

#include <cstddef>
#include <cstdint>

namespace spark::app::voice_recording_limits {

inline constexpr std::uint32_t kSampleRate = 16000U;
inline constexpr std::uint32_t kMaxDurationMs = 45000U;
inline constexpr std::size_t kMaxSampleCount =
    static_cast<std::size_t>(kSampleRate) * kMaxDurationMs / 1000U;
inline constexpr std::size_t kMaximumPcmBytes =
    kMaxSampleCount * sizeof(std::int16_t);

static_assert(kMaxSampleCount == 720000U);
static_assert(kMaximumPcmBytes == 1440000U);

}  // namespace spark::app::voice_recording_limits
