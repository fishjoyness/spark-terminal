#pragma once

#include <atomic>
#include <cstdint>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace spark::app {

class TimerAlarmWorker {
public:
    static constexpr std::uint32_t kTaskStackBytes = 3072U;

    bool trigger(std::uint16_t duration_minutes);
    void stop();
    bool active() const;

private:
    static void task_entry(void* context);
    void task_loop();

    TaskHandle_t task_ = nullptr;
    std::atomic_bool active_{false};
    std::atomic_bool stop_requested_{false};
    std::atomic<std::uint16_t> duration_minutes_{0U};
};

}  // namespace spark::app
