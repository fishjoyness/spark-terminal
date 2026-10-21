#pragma once

#include <cstdint>

namespace spark::app {

class BrightnessStore {
public:
    std::uint8_t load() const;
    bool save(std::uint8_t percent) const;
};

}  // namespace spark::app
