#include "network/http_request_gate.h"

namespace spark::network {
namespace {

SemaphoreHandle_t http_request_gate()
{
    static StaticSemaphore_t storage{};
    static SemaphoreHandle_t gate = xSemaphoreCreateMutexStatic(&storage);
    return gate;
}

}  // namespace

HttpRequestGuard::HttpRequestGuard()
    : gate_(http_request_gate())
{
    acquired_ = gate_ != nullptr && xSemaphoreTake(gate_, portMAX_DELAY) == pdTRUE;
}

HttpRequestGuard::~HttpRequestGuard()
{
    if (acquired_) xSemaphoreGive(gate_);
}

HttpRequestReservation::~HttpRequestReservation()
{
    release();
}

bool HttpRequestReservation::try_acquire()
{
    if (acquired_) return true;
    gate_ = http_request_gate();
    acquired_ = gate_ != nullptr && xSemaphoreTake(gate_, 0) == pdTRUE;
    return acquired_;
}

void HttpRequestReservation::release()
{
    if (!acquired_) return;
    xSemaphoreGive(gate_);
    acquired_ = false;
}

}  // namespace spark::network
