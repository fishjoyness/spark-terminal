#pragma once

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_psram.h"

namespace spark::network {

inline void log_tls_heap_state(const char* tag, const char* stage)
{
    const bool psram_initialized = esp_psram_is_initialized();
    ESP_LOGI(
        tag,
        "TLS_HEAP stage=%s internal_free=%u internal_min=%u internal_largest=%u "
        "dma_free=%u dma_min=%u dma_largest=%u "
        "psram_initialized=%s psram_size=%u psram_free=%u psram_min=%u "
        "psram_largest=%u",
        stage,
        static_cast<unsigned>(heap_caps_get_free_size(
            MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
        static_cast<unsigned>(heap_caps_get_minimum_free_size(
            MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
        static_cast<unsigned>(heap_caps_get_largest_free_block(
            MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
        static_cast<unsigned>(heap_caps_get_free_size(
            MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA)),
        static_cast<unsigned>(heap_caps_get_minimum_free_size(
            MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA)),
        static_cast<unsigned>(heap_caps_get_largest_free_block(
            MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA)),
        psram_initialized ? "true" : "false",
        static_cast<unsigned>(psram_initialized ? esp_psram_get_size() : 0U),
        static_cast<unsigned>(heap_caps_get_free_size(
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)),
        static_cast<unsigned>(heap_caps_get_minimum_free_size(
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)),
        static_cast<unsigned>(heap_caps_get_largest_free_block(
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
}

}  // namespace spark::network
