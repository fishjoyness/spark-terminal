#pragma once

#include <cstddef>
#include <cstdint>

namespace spark::ui {

void format_duration_zh(
    std::uint32_t duration_seconds,
    char* output,
    std::size_t output_size);

}  // namespace spark::ui
