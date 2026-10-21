#pragma once

#include <cstddef>
#include <cstdint>

namespace spark::connectivity {

inline constexpr std::size_t kMaximumSavedWifiProfiles = 5U;
inline constexpr std::size_t kMaximumScannedWifiNetworks = 8U;
using SharedNetworkWork = void (*)(void* context);

struct WifiUiNetwork {
    char ssid[33]{};
    bool saved = false;
    bool connected = false;
    std::int8_t rssi = -127;
};

struct WifiUiSnapshot {
    bool connected = false;
    bool scanning = false;
    char current_ssid[33]{};
    char ip[16]{};
    std::int8_t rssi = -127;
    WifiUiNetwork networks[kMaximumSavedWifiProfiles + kMaximumScannedWifiNetworks]{};
    std::size_t network_count = 0U;
};

class TerminalConnectivity {
public:
    // Initializes only the shared NVS-backed Wi-Fi STA path. It deliberately
    // does not start BLE provisioning or the device-v1 bootstrap worker.
    bool init_network_only();
    bool init();
    bool wifi_connected() const;
    bool has_wifi_profiles() const;
    bool has_device_token() const;
    bool enter_provisioning(char* device_name, std::size_t device_name_size,
                            char* verification_code, std::size_t verification_code_size);
    void leave_provisioning();
    bool consume_provisioning_success();
    bool provisioning_expired() const;
    bool start_wifi_scan();
    WifiUiSnapshot wifi_ui_snapshot() const;
    bool connect_saved_network(const char* ssid);
    bool shutdown_for_sleep();

    // DEVICE_API reserves one internal-RAM 12 KB worker for pairing and other
    // TLS-heavy network work. Voice reuses that worker instead of allocating
    // another large internal task stack. Registration is single-owner and the
    // callback must return after processing the currently queued work.
    bool register_shared_network_work(SharedNetworkWork work, void* context);
    bool notify_shared_network_work();

    // Called only by the encrypted BLE GATT command characteristic.
    bool handle_command(const char* request, std::size_t request_size,
                        char* response, std::size_t response_size);

private:
    bool init_provisioning_only();
    bool network_initialized_ = false;
    bool ble_initialized_ = false;
    bool initialized_ = false;
};

TerminalConnectivity& terminal_connectivity();

}  // namespace spark::connectivity
