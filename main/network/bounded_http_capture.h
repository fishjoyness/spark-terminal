#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace spark::network {

enum class HttpCaptureError : std::uint8_t {
    kNone = 0,
    kAllocationFailed,
    kResponseTooLarge,
};

// Captures a streamed HTTP response into caller-owned storage. `capacity`
// includes the trailing NUL byte, so the maximum payload is capacity - 1.
// The first error is sticky and subsequent chunks are ignored.
struct BoundedHttpCapture {
    char* data = nullptr;
    std::size_t capacity = 0U;
    std::size_t length = 0U;
    HttpCaptureError error = HttpCaptureError::kNone;
};

inline BoundedHttpCapture make_bounded_http_capture(char* storage, std::size_t capacity)
{
    BoundedHttpCapture capture{storage, capacity, 0U, HttpCaptureError::kNone};
    if (storage == nullptr || capacity == 0U) {
        capture.error = HttpCaptureError::kAllocationFailed;
    } else {
        storage[0] = '\0';
    }
    return capture;
}

inline bool append_bounded_http_data(
    BoundedHttpCapture& capture, const void* data, std::size_t length)
{
    if (capture.error != HttpCaptureError::kNone) return false;
    if (data == nullptr && length != 0U) {
        capture.error = HttpCaptureError::kResponseTooLarge;
        return false;
    }
    const std::size_t payload_capacity = capture.capacity - 1U;
    if (capture.length > payload_capacity ||
        length > payload_capacity - capture.length) {
        capture.error = HttpCaptureError::kResponseTooLarge;
        return false;
    }
    if (length != 0U) {
        std::memcpy(capture.data + capture.length, data, length);
        capture.length += length;
    }
    capture.data[capture.length] = '\0';
    return true;
}

inline const char* http_capture_error_name(HttpCaptureError error)
{
    switch (error) {
        case HttpCaptureError::kNone: return "NONE";
        case HttpCaptureError::kAllocationFailed: return "ALLOCATION_FAILED";
        case HttpCaptureError::kResponseTooLarge: return "RESPONSE_TOO_LARGE";
    }
    return "UNKNOWN";
}

}  // namespace spark::network
