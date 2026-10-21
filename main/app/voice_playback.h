#pragma once

#include <cstdint>

#include "audio/pcm_playback_buffer.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

namespace spark::app {

struct VoicePlaybackResult {
    std::uint32_t generation = 0U;
    bool success = false;
    bool cancelled = false;
    esp_err_t error = ESP_OK;
};

class VoicePlaybackWorker {
public:
    static constexpr std::uint32_t kTaskStackBytes = 4096U;

    bool submit(audio::PcmPlaybackBuffer* pcm, std::uint32_t generation);
    void cancel_generation(std::uint32_t generation);
    void set_volume_percent(std::uint8_t percent);
    std::uint8_t volume_percent() const;
    bool poll(VoicePlaybackResult* result);
    bool active() const;

    static void release(audio::PcmPlaybackBuffer* pcm);

private:
    struct Request {
        audio::PcmPlaybackBuffer pcm{};
        std::uint32_t generation = 0U;
    };

    static void task_entry(void* context);
    void task_loop();
    bool ensure_queues();
    bool generation_cancelled(std::uint32_t generation) const;
    bool queue_request(const Request& request);

    QueueHandle_t request_queue_ = nullptr;
    QueueHandle_t result_queue_ = nullptr;
    TaskHandle_t task_ = nullptr;
    std::uint32_t cancelled_generation_ = 0U;
    std::uint32_t active_generation_ = 0U;
    std::uint32_t volume_percent_ = 100U;
};

}  // namespace spark::app
