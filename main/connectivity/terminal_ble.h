#pragma once

#include <cstdint>

namespace spark::connectivity {

bool terminal_ble_init();
bool terminal_ble_start_advertising(const char* device_name,
                                    std::uint32_t verification_code);
bool terminal_ble_notify_response(const char* response);
void terminal_ble_stop_advertising();
bool terminal_ble_shutdown();

}  // namespace spark::connectivity
