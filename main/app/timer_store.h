#pragma once

#include <cstdint>

namespace spark::app {

class TimerStore {
public:
    std::uint16_t load() const;
    bool save(std::uint16_t minutes) const;
};

}  // namespace spark::app
