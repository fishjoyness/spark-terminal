#pragma once

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

namespace spark::network {

// Serializes the two DEVICE_API HTTPS clients. Concurrent TLS handshakes have
// a large internal-RAM peak on ESP32-S3 even when bulk TLS allocations use
// PSRAM.
class HttpRequestGuard {
public:
    HttpRequestGuard();
    ~HttpRequestGuard();

    HttpRequestGuard(const HttpRequestGuard&) = delete;
    HttpRequestGuard& operator=(const HttpRequestGuard&) = delete;

    explicit operator bool() const { return acquired_; }

private:
    SemaphoreHandle_t gate_ = nullptr;
    bool acquired_ = false;
};

// Reserves the same gate without blocking. I2S owners use this before
// allocating DMA memory so an already-running TLS request makes them defer,
// while a successful reservation prevents a new TLS peak until I2S teardown.
// acquire/release must run on the same FreeRTOS task because the gate is a
// mutex with priority inheritance.
class HttpRequestReservation {
public:
    HttpRequestReservation() = default;
    ~HttpRequestReservation();

    HttpRequestReservation(const HttpRequestReservation&) = delete;
    HttpRequestReservation& operator=(const HttpRequestReservation&) = delete;

    bool try_acquire();
    void release();
    explicit operator bool() const { return acquired_; }

private:
    SemaphoreHandle_t gate_ = nullptr;
    bool acquired_ = false;
};

}  // namespace spark::network
