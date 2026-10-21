#pragma once

#include <cstddef>
#include <cstdint>

namespace spark::audio {

// Plain single-owner PSRAM token. Ownership moves from HTTP worker to
// playback worker and is released exactly once with heap_caps_free().
struct PcmPlaybackBuffer {
    std::int16_t* samples = nullptr;
    std::size_t bytes = 0U;
    std::uint32_t sample_rate = 0U;
};

}  // namespace spark::audio
