#include "connectivity/terminal_connectivity.h"
#include "network/http_request_gate.h"
#include "network/bounded_http_capture.h"
#include "network/bootstrap_request_latch.h"
#include "network/tls_heap_diagnostics.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <cstring>
#include <new>
#include <string>
#include <vector>

#if SPARK_BLE_PROVISIONING
#include "connectivity/terminal_ble.h"
#endif

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

namespace spark::connectivity {
namespace {

constexpr char kTag[] = "spark_connectivity";
constexpr char kApiBaseUrl[] = "https://api.spark.yelujoy.cn";
constexpr char kApiVersion[] = "device-v1";
constexpr char kFirmwareVersion[] = "0.1.1";
constexpr char kNvsNamespace[] = "spark_term";
constexpr std::size_t kMaxProfiles = 5;
constexpr int64_t kProvisioningTtlUs = 3LL * 60LL * 1000LL * 1000LL;
constexpr uint32_t kPairingTaskStackBytes = 12288;
constexpr std::size_t kPairingResponseCapacity = 4U * 1024U;
constexpr std::size_t kBootstrapResponseCapacity = 40U * 1024U;
#if SPARK_WIFI_PROVISIONING_ONLY
constexpr int64_t kWifiConnectTimeoutUs = 25LL * 1000LL * 1000LL;
constexpr uint32_t kProvisioningTaskStackBytes = 5120;
#endif

struct WifiProfile {
    std::string ssid;
    std::string password;
};

struct PairTaskRequest {
    std::string pairing_code;
    std::string request_id;
};

struct RuntimeState {
    SemaphoreHandle_t mutex = nullptr;
    std::vector<WifiProfile> profiles;
    std::string device_token;
    std::string device_uid;
    std::string state = "LOCAL";
    std::string api_version;
    std::string plans_version;
    std::string last_synced_at;
    std::string pairing_error;
    int catalog_version = -1;
    std::uint32_t verification_code = 0;
    int64_t verification_expires_us = 0;
    bool wifi_started = false;
    bool wifi_connected = false;
    bool wifi_link_up = false;
    bool wifi_connect_requested = false;
    bool intentional_disconnect_pending = false;
    bool sntp_initialized = false;
    std::size_t wifi_candidate = 0;
    bool wifi_scanning = false;
    std::vector<std::pair<std::string, std::int8_t>> scanned_networks;
#if !SPARK_WIFI_PROVISIONING_ONLY
    PairTaskRequest* pending_pair_request = nullptr;
    bool pairing_in_progress = false;
#endif
#if SPARK_WIFI_PROVISIONING_ONLY
    std::uint8_t last_disconnect_reason = 0;
    bool provisioning_request_pending = false;
    bool provisioning_success_ready = false;
    std::string provisioning_request_id;
    std::string provisioning_ssid;
    std::string provisioning_password;
    bool provisioning_requires_pairing = false;
    int64_t provisioning_deadline_us = 0;
    TaskHandle_t provisioning_task = nullptr;
    bool pairing_request_pending = false;
    std::string pairing_request_id;
    TaskHandle_t pairing_task = nullptr;
#endif
};

RuntimeState g_state;

#if !SPARK_WIFI_PROVISIONING_ONLY
StaticTask_t g_connectivity_worker_tcb{};
StackType_t g_connectivity_worker_stack[kPairingTaskStackBytes]{};
TaskHandle_t g_connectivity_worker = nullptr;
network::BootstrapRequestLatch g_post_pair_bootstrap;
SharedNetworkWork g_shared_network_work = nullptr;
void* g_shared_network_work_context = nullptr;
#endif

class Lock {
public:
    Lock() { xSemaphoreTake(g_state.mutex, portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(g_state.mutex); }
};

uint32_t stack_hwm_bytes()
{
    return static_cast<uint32_t>(uxTaskGetStackHighWaterMark(nullptr));
}

void log_task_memory(const char* event, BaseType_t result, uint32_t stack_bytes)
{
    ESP_LOGI(
        kTag,
        "%s result=%ld stackBytes=%lu internalFree=%u internalMin=%u internalLargest=%u",
        event,
        static_cast<long>(result),
        static_cast<unsigned long>(stack_bytes),
        static_cast<unsigned>(heap_caps_get_free_size(
            MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
        static_cast<unsigned>(heap_caps_get_minimum_free_size(
            MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
        static_cast<unsigned>(heap_caps_get_largest_free_block(
            MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)));
}

const char* wifi_disconnect_reason_name(std::uint8_t reason)
{
    switch (reason) {
        case WIFI_REASON_UNSPECIFIED: return "UNSPECIFIED";
        case WIFI_REASON_AUTH_EXPIRE: return "AUTH_EXPIRE";
        case WIFI_REASON_AUTH_LEAVE: return "AUTH_LEAVE";
        case WIFI_REASON_DISASSOC_DUE_TO_INACTIVITY: return "DISASSOC_INACTIVITY";
        case WIFI_REASON_ASSOC_TOOMANY: return "ASSOC_TOO_MANY";
        case WIFI_REASON_CLASS2_FRAME_FROM_NONAUTH_STA: return "CLASS2_NONAUTH";
        case WIFI_REASON_CLASS3_FRAME_FROM_NONASSOC_STA: return "CLASS3_NONASSOC";
        case WIFI_REASON_ASSOC_LEAVE: return "ASSOC_LEAVE";
        case WIFI_REASON_ASSOC_NOT_AUTHED: return "ASSOC_NOT_AUTHED";
        case WIFI_REASON_DISASSOC_PWRCAP_BAD: return "DISASSOC_PWRCAP_BAD";
        case WIFI_REASON_DISASSOC_SUPCHAN_BAD: return "DISASSOC_SUPCHAN_BAD";
        case WIFI_REASON_BSS_TRANSITION_DISASSOC: return "BSS_TRANSITION_DISASSOC";
        case WIFI_REASON_IE_INVALID: return "IE_INVALID";
        case WIFI_REASON_MIC_FAILURE: return "MIC_FAILURE";
        case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT: return "4WAY_HANDSHAKE_TIMEOUT";
        case WIFI_REASON_GROUP_KEY_UPDATE_TIMEOUT: return "GROUP_KEY_UPDATE_TIMEOUT";
        case WIFI_REASON_IE_IN_4WAY_DIFFERS: return "IE_IN_4WAY_DIFFERS";
        case WIFI_REASON_GROUP_CIPHER_INVALID: return "GROUP_CIPHER_INVALID";
        case WIFI_REASON_PAIRWISE_CIPHER_INVALID: return "PAIRWISE_CIPHER_INVALID";
        case WIFI_REASON_AKMP_INVALID: return "AKMP_INVALID";
        case WIFI_REASON_UNSUPP_RSN_IE_VERSION: return "UNSUPPORTED_RSN_IE_VERSION";
        case WIFI_REASON_INVALID_RSN_IE_CAP: return "INVALID_RSN_IE_CAP";
        case WIFI_REASON_802_1X_AUTH_FAILED: return "802_1X_AUTH_FAILED";
        case WIFI_REASON_CIPHER_SUITE_REJECTED: return "CIPHER_SUITE_REJECTED";
        case WIFI_REASON_BEACON_TIMEOUT: return "BEACON_TIMEOUT";
        case WIFI_REASON_NO_AP_FOUND: return "NO_AP_FOUND";
        case WIFI_REASON_AUTH_FAIL: return "AUTH_FAIL";
        case WIFI_REASON_ASSOC_FAIL: return "ASSOC_FAIL";
        case WIFI_REASON_HANDSHAKE_TIMEOUT: return "HANDSHAKE_TIMEOUT";
        case WIFI_REASON_CONNECTION_FAIL: return "CONNECTION_FAIL";
        case WIFI_REASON_AP_TSF_RESET: return "AP_TSF_RESET";
        case WIFI_REASON_ROAMING: return "ROAMING";
        case WIFI_REASON_ASSOC_COMEBACK_TIME_TOO_LONG: return "ASSOC_COMEBACK_TOO_LONG";
        case WIFI_REASON_SA_QUERY_TIMEOUT: return "SA_QUERY_TIMEOUT";
        case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
            return "NO_AP_COMPATIBLE_SECURITY";
        case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
            return "NO_AP_AUTHMODE_THRESHOLD";
        case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
            return "NO_AP_RSSI_THRESHOLD";
        default: return "UNKNOWN";
    }
}

void sntp_time_sync_notification(struct timeval* tv)
{
    if (tv == nullptr) return;
    std::time_t utc = tv->tv_sec;
    std::tm shanghai{};
    localtime_r(&utc, &shanghai);
    ESP_LOGI(
        kTag,
        "SNTP_SYNC_SUCCESS epoch=%lld local=%04d-%02d-%02dT%02d:%02d:%02d+08:00",
        static_cast<long long>(utc),
        shanghai.tm_year + 1900,
        shanghai.tm_mon + 1,
        shanghai.tm_mday,
        shanghai.tm_hour,
        shanghai.tm_min,
        shanghai.tm_sec);
}

bool initialize_sntp()
{
    setenv("TZ", "CST-8", 1);
    tzset();
    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    config.start = false;
    config.wait_for_sync = false;
    config.sync_cb = &sntp_time_sync_notification;
    const esp_err_t result = esp_netif_sntp_init(&config);
    ESP_LOGI(kTag, "SNTP_INIT server=pool.ntp.org timezone=CST-8 result=%s",
             esp_err_to_name(result));
    return result == ESP_OK;
}

const char* safe_command_type(const std::string& operation)
{
    if (operation == "wifi.list") return "wifi.list";
    if (operation == "wifi.upsert") return "wifi.upsert";
    if (operation == "wifi.delete") return "wifi.delete";
    if (operation == "wifi.reorder") return "wifi.reorder";
    if (operation == "account.bind") return "account.bind";
    if (operation == "status") return "status";
    return "unknown";
}

std::string nvs_string(nvs_handle_t handle, const char* key)
{
    std::size_t size = 0;
    if (nvs_get_str(handle, key, nullptr, &size) != ESP_OK || size <= 1) {
        return {};
    }
    // nvs_get_str writes the trailing NUL as part of `size`, so reserve room
    // for it and trim it before returning the C++ string.
    std::string result(size, '\0');
    if (nvs_get_str(handle, key, result.data(), &size) != ESP_OK) {
        return {};
    }
    result.resize(size - 1);
    return result;
}

bool persist_profiles()
{
    nvs_handle_t handle = 0;
    if (nvs_open(kNvsNamespace, NVS_READWRITE, &handle) != ESP_OK) {
        return false;
    }
    std::vector<WifiProfile> snapshot;
    {
        Lock lock;
        snapshot = g_state.profiles;
    }
    esp_err_t error = nvs_set_u8(handle, "profile_count", static_cast<uint8_t>(snapshot.size()));
    for (std::size_t index = 0; error == ESP_OK && index < kMaxProfiles; ++index) {
        char ssid_key[8]{};
        char password_key[8]{};
        std::snprintf(ssid_key, sizeof(ssid_key), "ssid%u", static_cast<unsigned>(index));
        std::snprintf(password_key, sizeof(password_key), "pwd%u", static_cast<unsigned>(index));
        if (index < snapshot.size()) {
            error = nvs_set_str(handle, ssid_key, snapshot[index].ssid.c_str());
            if (error == ESP_OK) {
                error = nvs_set_str(handle, password_key, snapshot[index].password.c_str());
            }
        } else {
            nvs_erase_key(handle, ssid_key);
            nvs_erase_key(handle, password_key);
        }
    }
    if (error == ESP_OK) error = nvs_commit(handle);
    nvs_close(handle);
    for (auto& profile : snapshot) {
        std::fill(profile.password.begin(), profile.password.end(), '\0');
    }
    return error == ESP_OK;
}

bool persist_device_token(const std::string& token)
{
    nvs_handle_t handle = 0;
    if (nvs_open(kNvsNamespace, NVS_READWRITE, &handle) != ESP_OK) return false;
    esp_err_t error = ESP_OK;
    if (token.empty()) {
        error = nvs_erase_key(handle, "device_token");
        if (error == ESP_ERR_NVS_NOT_FOUND) error = ESP_OK;
    } else {
        error = nvs_set_str(handle, "device_token", token.c_str());
    }
    if (error == ESP_OK) error = nvs_commit(handle);
    nvs_close(handle);
    return error == ESP_OK;
}

void load_local_state()
{
    nvs_handle_t handle = 0;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &handle) != ESP_OK) return;
    uint8_t count = 0;
    nvs_get_u8(handle, "profile_count", &count);
    count = static_cast<uint8_t>(std::min<std::size_t>(count, kMaxProfiles));
    std::vector<WifiProfile> profiles;
    for (uint8_t index = 0; index < count; ++index) {
        char ssid_key[8]{};
        char password_key[8]{};
        std::snprintf(ssid_key, sizeof(ssid_key), "ssid%u", index);
        std::snprintf(password_key, sizeof(password_key), "pwd%u", index);
        std::string ssid = nvs_string(handle, ssid_key);
        std::string password = nvs_string(handle, password_key);
        if (!ssid.empty() && !password.empty()) profiles.push_back({ssid, password});
    }
    std::string token = nvs_string(handle, "device_token");
    nvs_close(handle);
    Lock lock;
    g_state.profiles = std::move(profiles);
    g_state.device_token = std::move(token);
    g_state.state = g_state.profiles.empty()
        ? "PENDING_PROVISIONING"
        : (g_state.device_token.empty() ? "PENDING_BINDING" : "LOCAL");
}

void connect_profile(std::size_t index, bool disconnect_first = true)
{
    WifiProfile profile;
    bool disconnect_active_connection = false;
    {
        Lock lock;
        if (index >= g_state.profiles.size()) return;
        profile = g_state.profiles[index];
        g_state.wifi_candidate = index;
        disconnect_active_connection = disconnect_first &&
            (g_state.wifi_link_up || g_state.wifi_connect_requested);
        if (disconnect_active_connection) {
            g_state.intentional_disconnect_pending = true;
        }
    }
    wifi_config_t config{};
    std::snprintf(reinterpret_cast<char*>(config.sta.ssid), sizeof(config.sta.ssid), "%s",
                  profile.ssid.c_str());
    std::snprintf(reinterpret_cast<char*>(config.sta.password), sizeof(config.sta.password), "%s",
                  profile.password.c_str());
    config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    config.sta.pmf_cfg.capable = true;
    config.sta.pmf_cfg.required = false;
    esp_err_t disconnect_result = ESP_OK;
    if (disconnect_active_connection) {
        disconnect_result = esp_wifi_disconnect();
        if (disconnect_result != ESP_OK) {
            Lock lock;
            g_state.intentional_disconnect_pending = false;
        }
    }
    const esp_err_t config_result = esp_wifi_set_config(WIFI_IF_STA, &config);
    const esp_err_t connect_result =
        config_result == ESP_OK ? esp_wifi_connect() : config_result;
    {
        Lock lock;
        g_state.wifi_connect_requested = connect_result == ESP_OK;
    }
    ESP_LOGI(
        kTag,
        "WIFI_CONNECT_REQUEST candidate=%u disconnectFirst=%s disconnectIssued=%s disconnect=%s config=%s connect=%s",
        static_cast<unsigned>(index),
        disconnect_first ? "true" : "false",
        disconnect_active_connection ? "true" : "false",
        esp_err_to_name(disconnect_result),
        esp_err_to_name(config_result),
        esp_err_to_name(connect_result));
    std::memset(config.sta.password, 0, sizeof(config.sta.password));
    std::fill(profile.password.begin(), profile.password.end(), '\0');
}

#if SPARK_WIFI_PROVISIONING_ONLY
bool connect_candidate(const std::string& ssid, const std::string& password)
{
    wifi_config_t config{};
    std::snprintf(reinterpret_cast<char*>(config.sta.ssid), sizeof(config.sta.ssid), "%s",
                  ssid.c_str());
    std::snprintf(reinterpret_cast<char*>(config.sta.password), sizeof(config.sta.password), "%s",
                  password.c_str());
    config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    config.sta.pmf_cfg.capable = true;
    config.sta.pmf_cfg.required = false;
    {
        Lock lock;
        g_state.wifi_connected = false;
    }
    ESP_LOGI(
        kTag,
        "WIFI_CONNECTING stackHwmBytes=%lu",
        static_cast<unsigned long>(stack_hwm_bytes()));
    esp_wifi_disconnect();
    const esp_err_t config_result = esp_wifi_set_config(WIFI_IF_STA, &config);
    const esp_err_t connect_result =
        config_result == ESP_OK ? esp_wifi_connect() : config_result;
    std::memset(config.sta.password, 0, sizeof(config.sta.password));
    return config_result == ESP_OK && connect_result == ESP_OK;
}
#endif

void wifi_event(void*, esp_event_base_t base, int32_t id, void* event_data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        bool connect_saved_profile = false;
        {
            Lock lock;
#if SPARK_WIFI_PROVISIONING_ONLY
            connect_saved_profile =
                !g_state.provisioning_request_pending && !g_state.profiles.empty();
#else
            connect_saved_profile = !g_state.profiles.empty();
#endif
        }
        ESP_LOGI(kTag, "WIFI_EVENT_STA_START savedProfile=%s",
                 connect_saved_profile ? "true" : "false");
        if (connect_saved_profile) connect_profile(0, false);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        const auto* connected =
            static_cast<const wifi_event_sta_connected_t*>(event_data);
        std::size_t candidate = 0U;
        {
            Lock lock;
            g_state.wifi_link_up = true;
            g_state.wifi_connect_requested = false;
            candidate = g_state.wifi_candidate;
        }
        ESP_LOGI(
            kTag,
            "WIFI_EVENT_STA_CONNECTED candidate=%u channel=%u authmode=%d aid=%u",
            static_cast<unsigned>(candidate),
            connected == nullptr ? 0U : static_cast<unsigned>(connected->channel),
            connected == nullptr ? -1 : static_cast<int>(connected->authmode),
            connected == nullptr ? 0U : static_cast<unsigned>(connected->aid));
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        std::uint16_t count = 0U;
        esp_wifi_scan_get_ap_num(&count);
        count = static_cast<std::uint16_t>(
            std::min<std::size_t>(count, kMaximumScannedWifiNetworks));
        std::vector<wifi_ap_record_t> records(count);
        if (count > 0U && esp_wifi_scan_get_ap_records(&count, records.data()) != ESP_OK) {
            count = 0U;
        }
        std::vector<std::pair<std::string, std::int8_t>> scanned;
        for (std::uint16_t index = 0U; index < count; ++index) {
            const char* ssid = reinterpret_cast<const char*>(records[index].ssid);
            if (ssid[0] == '\0') continue;
            const bool duplicate = std::any_of(
                scanned.begin(), scanned.end(),
                [ssid](const auto& entry) { return entry.first == ssid; });
            if (!duplicate) scanned.emplace_back(ssid, records[index].rssi);
        }
        {
            Lock lock;
            g_state.scanned_networks = std::move(scanned);
            g_state.wifi_scanning = false;
        }
        ESP_LOGI(kTag, "WIFI_SCAN_DONE networks=%u", static_cast<unsigned>(count));
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        std::size_t next = 0;
#if SPARK_WIFI_PROVISIONING_ONLY
        bool retry_candidate = false;
#endif
        bool has_profile = false;
        bool intentional_disconnect = false;
        const auto* disconnected =
            static_cast<const wifi_event_sta_disconnected_t*>(event_data);
        const std::uint8_t disconnect_reason =
            disconnected == nullptr ? 0U : disconnected->reason;
        {
            Lock lock;
            g_state.wifi_connected = false;
            g_state.wifi_link_up = false;
            intentional_disconnect = g_state.intentional_disconnect_pending;
            g_state.intentional_disconnect_pending = false;
            if (!intentional_disconnect) {
                g_state.wifi_connect_requested = false;
            }
#if SPARK_WIFI_PROVISIONING_ONLY
            retry_candidate = g_state.provisioning_request_pending;
            g_state.last_disconnect_reason = disconnect_reason;
#endif
            if (!g_state.profiles.empty()) {
                has_profile = true;
#if SPARK_WIFI_PROVISIONING_ONLY
                next = g_state.provisioning_request_pending
                    ? 0U
                    : (g_state.wifi_candidate + 1U) % g_state.profiles.size();
#else
                next = (g_state.wifi_candidate + 1U) % g_state.profiles.size();
#endif
            }
            if (g_state.device_token.empty()) g_state.state = "PENDING_BINDING";
        }
        ESP_LOGW(
            kTag,
            "WIFI_EVENT_STA_DISCONNECTED reason=%u reasonName=%s rssi=%d nextCandidate=%u intentional=%s retry=%s",
            static_cast<unsigned>(disconnect_reason),
            wifi_disconnect_reason_name(disconnect_reason),
            disconnected == nullptr ? 0 : static_cast<int>(disconnected->rssi),
            static_cast<unsigned>(next),
            intentional_disconnect ? "true" : "false",
            has_profile && !intentional_disconnect ? "true" : "false");
        if (intentional_disconnect) return;
#if SPARK_WIFI_PROVISIONING_ONLY
        {
            Lock lock;
            retry_candidate = g_state.provisioning_request_pending;
            // Keep rotating through saved profiles. profile[0] is the most
            // recently successful network, while later entries are fallbacks.
        }
        if (retry_candidate) {
            ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_connect());
        } else if (has_profile) {
            connect_profile(next, false);
        }
#else
        if (has_profile) connect_profile(next, false);
#endif
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const auto* got_ip = static_cast<const ip_event_got_ip_t*>(event_data);
        bool reorder_profiles = false;
        {
            Lock lock;
            g_state.wifi_connected = true;
            if (g_state.wifi_candidate > 0U &&
                g_state.wifi_candidate < g_state.profiles.size()) {
                WifiProfile connected = std::move(g_state.profiles[g_state.wifi_candidate]);
                g_state.profiles.erase(g_state.profiles.begin() + g_state.wifi_candidate);
                g_state.profiles.insert(g_state.profiles.begin(), std::move(connected));
                g_state.wifi_candidate = 0U;
                reorder_profiles = true;
            }
#if SPARK_WIFI_PROVISIONING_ONLY
            g_state.last_disconnect_reason = 0;
            g_state.state = "LOCAL";
#else
            g_state.state = g_state.device_token.empty() ? "PENDING_BINDING" : "SYNCING";
#endif
        }
        if (reorder_profiles && !persist_profiles()) {
            ESP_LOGW(kTag, "WIFI_RECENT_PROFILE_PERSIST result=FAILED credentials=hidden");
        }
        if (got_ip != nullptr) {
            ESP_LOGI(
                kTag,
                "IP_EVENT_STA_GOT_IP ip=" IPSTR " gateway=" IPSTR
                " netmask=" IPSTR " changed=%s stackHwmBytes=%lu",
                IP2STR(&got_ip->ip_info.ip),
                IP2STR(&got_ip->ip_info.gw),
                IP2STR(&got_ip->ip_info.netmask),
                got_ip->ip_changed ? "true" : "false",
                static_cast<unsigned long>(stack_hwm_bytes()));
        } else {
            ESP_LOGI(
                kTag,
                "IP_EVENT_STA_GOT_IP details=unavailable stackHwmBytes=%lu",
                static_cast<unsigned long>(stack_hwm_bytes()));
        }
        bool sntp_initialized = false;
        {
            Lock lock;
            sntp_initialized = g_state.sntp_initialized;
        }
        if (sntp_initialized) {
            const esp_err_t sntp_result = esp_netif_sntp_start();
            ESP_LOGI(kTag, "SNTP_START after=IP_EVENT_STA_GOT_IP result=%s",
                     esp_err_to_name(sntp_result));
        }
    }
}

bool start_wifi(bool allow_empty = false)
{
    {
        Lock lock;
        if (g_state.wifi_started) return true;
        if (g_state.profiles.empty() && !allow_empty) return false;
        g_state.wifi_started = true;
    }
    auto fail_start = []() {
        Lock lock;
        g_state.wifi_started = false;
        g_state.wifi_connected = false;
        return false;
    };
    const esp_err_t netif_result = esp_netif_init();
    if (netif_result != ESP_OK && netif_result != ESP_ERR_INVALID_STATE) {
        return fail_start();
    }
    const esp_err_t event_loop_result = esp_event_loop_create_default();
    if (event_loop_result != ESP_OK && event_loop_result != ESP_ERR_INVALID_STATE) {
        return fail_start();
    }
    if (esp_netif_get_handle_from_ifkey("WIFI_STA_DEF") == nullptr &&
        esp_netif_create_default_wifi_sta() == nullptr) {
        return fail_start();
    }
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    const esp_err_t wifi_init_result = esp_wifi_init(&init);
    if (wifi_init_result != ESP_OK && wifi_init_result != ESP_ERR_WIFI_INIT_STATE) {
        return fail_start();
    }
    if (esp_event_handler_register(
            WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event, nullptr) != ESP_OK ||
        esp_event_handler_register(
            IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event, nullptr) != ESP_OK ||
        esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK ||
        esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK) {
        return fail_start();
    }
    const bool sntp_initialized = initialize_sntp();
    {
        Lock lock;
        g_state.sntp_initialized = sntp_initialized;
    }
    const esp_err_t start_result = esp_wifi_start();
    if (start_result != ESP_OK && start_result != ESP_ERR_WIFI_CONN) {
        return fail_start();
    }
    const esp_err_t power_save_result = esp_wifi_set_ps(WIFI_PS_NONE);
    if (power_save_result != ESP_OK) {
        ESP_LOGE(kTag, "WIFI_POWER_SAVE mode=NONE result=%s",
                 esp_err_to_name(power_save_result));
        return fail_start();
    }
    ESP_LOGI(kTag, "WIFI_POWER_SAVE mode=NONE result=ESP_OK");
    return true;
}

struct HttpResponse {
    int status = 0;
    char* body = nullptr;
    network::BoundedHttpCapture capture{};

    explicit HttpResponse(std::size_t capacity)
        : body(static_cast<char*>(heap_caps_malloc(
              capacity, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT))),
          capture(network::make_bounded_http_capture(body, capacity))
    {
    }

    ~HttpResponse()
    {
        if (body != nullptr) heap_caps_free(body);
    }

    HttpResponse(const HttpResponse&) = delete;
    HttpResponse& operator=(const HttpResponse&) = delete;
};

esp_err_t http_event(esp_http_client_event_t* event)
{
    auto* response = static_cast<HttpResponse*>(event->user_data);
    if (response == nullptr) return ESP_OK;
    if (event->event_id == HTTP_EVENT_ON_DATA && event->data_len > 0 &&
        !network::append_bounded_http_data(
            response->capture, event->data,
            static_cast<std::size_t>(event->data_len))) {
        return ESP_FAIL;
    }
    return ESP_OK;
}

bool http_json(const char* path, esp_http_client_method_t method,
               const std::string& body, const char* token,
               HttpResponse& response)
{
    network::log_tls_heap_state(kTag, "response_buffer_allocated");
    if (response.capture.error != network::HttpCaptureError::kNone) {
        ESP_LOGE(kTag, "HTTP_RESPONSE_ALLOC_FAILED path=%s capacity=%u memory=PSRAM",
                 path, static_cast<unsigned>(response.capture.capacity));
        return false;
    }
    char url[256]{};
    if (path == nullptr ||
        std::snprintf(url, sizeof(url), "%s%s", kApiBaseUrl, path) >=
            static_cast<int>(sizeof(url))) {
        ESP_LOGE(kTag, "HTTP_URL_REJECTED reason=too_long");
        return false;
    }
    char authorization[520]{};
    if (token != nullptr && token[0] != '\0' &&
        std::snprintf(authorization, sizeof(authorization), "Device %s", token) >=
            static_cast<int>(sizeof(authorization))) {
        ESP_LOGE(kTag, "HTTP_AUTH_REJECTED reason=token_too_long");
        return false;
    }
    network::HttpRequestGuard request_guard;
    if (!request_guard) {
        ESP_LOGE(kTag, "HTTP_REQUEST_GATE unavailable path=%s", path);
        return false;
    }
    esp_http_client_config_t config{};
    config.url = url;
    config.timeout_ms = 10000;
    config.event_handler = http_event;
    config.user_data = &response;
    config.crt_bundle_attach = esp_crt_bundle_attach;
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == nullptr) {
        ESP_LOGE(kTag, "HTTP_CLIENT_INIT_FAILED path=%s", path);
        std::memset(authorization, 0, sizeof(authorization));
        return false;
    }
    esp_http_client_set_method(client, method);
    esp_http_client_set_header(client, "Accept", "application/json");
    esp_http_client_set_header(client, "X-Spark-Firmware-Version", kFirmwareVersion);
    if (authorization[0] != '\0') {
        esp_http_client_set_header(client, "Authorization", authorization);
    }
    if (!body.empty()) {
        esp_http_client_set_header(client, "Content-Type", "application/json");
        esp_http_client_set_post_field(client, body.c_str(), static_cast<int>(body.size()));
    }
    network::log_tls_heap_state(kTag, "before_perform");
    const esp_err_t perform_result = esp_http_client_perform(client);
    if (perform_result == ESP_OK &&
        response.capture.error == network::HttpCaptureError::kNone) {
        response.status = esp_http_client_get_status_code(client);
    }
    network::log_tls_heap_state(kTag, "after_perform");
    esp_http_client_cleanup(client);
    std::memset(authorization, 0, sizeof(authorization));
    network::log_tls_heap_state(kTag, "after_cleanup");
    ESP_LOGI(kTag, "HTTP_RESPONSE_RESULT path=%s status=%d bytes=%u capacity=%u error=%s",
             path, response.status, static_cast<unsigned>(response.capture.length),
             static_cast<unsigned>(response.capture.capacity),
             network::http_capture_error_name(response.capture.error));
    return perform_result == ESP_OK &&
           response.capture.error == network::HttpCaptureError::kNone;
}

cJSON* api_data(const char* body, std::size_t length)
{
    if (body == nullptr) return nullptr;
    cJSON* root = cJSON_ParseWithLength(body, length);
    if (root == nullptr) return nullptr;
    cJSON* data = cJSON_DetachItemFromObject(root, "data");
    cJSON_Delete(root);
    return data;
}

std::string json_string(cJSON* object, const char* key)
{
    cJSON* item = cJSON_GetObjectItemCaseSensitive(object, key);
    return cJSON_IsString(item) && item->valuestring != nullptr ? item->valuestring : "";
}

std::string api_error_code(const char* body, std::size_t length)
{
    if (body == nullptr) return {};
    cJSON* root = cJSON_ParseWithLength(body, length);
    if (root == nullptr) return {};
    std::string code = json_string(root, "code");
    cJSON_Delete(root);
    return code;
}

#if !SPARK_WIFI_PROVISIONING_ONLY
void sync_bootstrap()
{
    char token[513]{};
    bool online = false;
    bool token_valid = false;
    {
        Lock lock;
        online = g_state.wifi_connected;
        token_valid = !g_state.device_token.empty() &&
            g_state.device_token.size() < sizeof(token);
        if (token_valid) {
            std::memcpy(token, g_state.device_token.data(), g_state.device_token.size());
            token[g_state.device_token.size()] = '\0';
        }
        if (online && token_valid) g_state.state = "SYNCING";
    }
    if (!online || !token_valid) return;
    network::log_tls_heap_state(kTag, "before_response_buffer_alloc");
    HttpResponse response(kBootstrapResponseCapacity);
    if (!http_json("/api/device/bootstrap", HTTP_METHOD_GET, {}, token, response)) {
        std::memset(token, 0, sizeof(token));
        Lock lock;
        g_state.state = "LOCAL";
        return;
    }
    std::memset(token, 0, sizeof(token));
    if (response.status == 401) {
        Lock lock;
        g_state.state = "REVOKED";
        return;
    }
    if (response.status != 200) {
        Lock lock;
        g_state.state = "LOCAL";
        return;
    }
    network::log_tls_heap_state(kTag, "before_bootstrap_parse");
    cJSON* data = api_data(response.body, response.capture.length);
    if (data == nullptr) return;
    cJSON* catalog = cJSON_GetObjectItemCaseSensitive(data, "catalog");
    cJSON* catalog_version = cJSON_GetObjectItemCaseSensitive(catalog, "catalogVersion");
    {
        Lock lock;
        g_state.api_version = json_string(data, "apiVersion");
        g_state.plans_version = json_string(data, "plansVersion");
        g_state.last_synced_at = json_string(data, "serverTime");
        g_state.catalog_version = cJSON_IsNumber(catalog_version)
            ? catalog_version->valueint : -1;
        g_state.state = "SYNCED";
    }
    cJSON_Delete(data);
    network::log_tls_heap_state(kTag, "after_bootstrap_parse");
}
#endif

#if SPARK_WIFI_PROVISIONING_ONLY
bool notify_pairing_result(
    const std::string& request_id, bool success, const char* error_message)
{
    cJSON* response = cJSON_CreateObject();
    if (response == nullptr) return false;
    cJSON_AddStringToObject(response, "requestId", request_id.c_str());
    if (success) {
        cJSON_AddTrueToObject(response, "ok");
        cJSON* data = cJSON_AddObjectToObject(response, "data");
        cJSON_AddStringToObject(data, "state", "DEVICE_READY");
        cJSON_AddBoolToObject(data, "wifiConnected", true);
        cJSON_AddBoolToObject(data, "deviceTokenPresent", true);
    } else {
        cJSON_AddFalseToObject(response, "ok");
        cJSON_AddStringToObject(response, "error", "PAIRING_FAILED");
        cJSON_AddStringToObject(
            response, "message",
            error_message == nullptr ? "设备配对失败" : error_message);
    }
    char* serialized = cJSON_PrintUnformatted(response);
    cJSON_Delete(response);
    if (serialized == nullptr) return false;
    const std::size_t length = std::strlen(serialized);
    const bool notified = length <= 500 && terminal_ble_notify_response(serialized);
    cJSON_free(serialized);
    return notified;
}
#endif

void perform_pairing(PairTaskRequest* task_request)
{
    std::string code = std::move(task_request->pairing_code);
    std::string request_id = std::move(task_request->request_id);
    delete task_request;
    {
        Lock lock;
#if SPARK_WIFI_PROVISIONING_ONLY
        g_state.pairing_task = xTaskGetCurrentTaskHandle();
#endif
        g_state.state = "PAIRING";
    }
    std::string device_uid;
    {
        Lock lock;
        device_uid = g_state.device_uid;
    }
    cJSON* body = cJSON_CreateObject();
    if (body != nullptr) {
        cJSON_AddStringToObject(body, "pairingCode", code.c_str());
        cJSON_AddStringToObject(body, "deviceType", "ESP32");
        cJSON_AddStringToObject(body, "deviceUid", device_uid.c_str());
        std::string display_name = "Spark-" + device_uid.substr(device_uid.size() - 4);
        cJSON_AddStringToObject(body, "displayName", display_name.c_str());
        cJSON_AddStringToObject(body, "firmwareVersion", kFirmwareVersion);
    }
    char* serialized = body == nullptr ? nullptr : cJSON_PrintUnformatted(body);
    std::string request = serialized == nullptr ? "" : serialized;
    if (serialized != nullptr) cJSON_free(serialized);
    cJSON_Delete(body);
    std::fill(code.begin(), code.end(), '\0');
    ESP_LOGI(kTag, "DEVICE_PAIR_STACK stage=before_http stackHwmBytes=%lu",
             static_cast<unsigned long>(stack_hwm_bytes()));
    network::log_tls_heap_state(kTag, "before_response_buffer_alloc");
    HttpResponse response(kPairingResponseCapacity);
    http_json("/api/device/pair", HTTP_METHOD_POST, request, nullptr, response);
    ESP_LOGI(kTag, "DEVICE_PAIR_STACK stage=after_http stackHwmBytes=%lu",
             static_cast<unsigned long>(stack_hwm_bytes()));
    std::fill(request.begin(), request.end(), '\0');
    cJSON* data = response.status == 200
        ? api_data(response.body, response.capture.length)
        : nullptr;
    cJSON* token_json = data == nullptr
        ? nullptr
        : cJSON_GetObjectItemCaseSensitive(data, "token");
    std::string token = cJSON_IsString(token_json) && token_json->valuestring != nullptr
        ? token_json->valuestring
        : "";
    const std::string scheme = data == nullptr
        ? ""
        : json_string(data, "authorizationScheme");
    if (cJSON_IsString(token_json) && token_json->valuestring != nullptr) {
        std::memset(token_json->valuestring, 0, std::strlen(token_json->valuestring));
    }
    cJSON_Delete(data);
    // The wire contract requires the literal scheme "Device". The raw token
    // is returned once to this ESP32 and never crosses the BLE application
    // payload.
    const bool pairing_succeeded =
        response.status == 200 && !token.empty() && token.size() <= 512 &&
        scheme == "Device" && persist_device_token(token);
    const std::string pairing_error = pairing_succeeded
        ? ""
        : (api_error_code(response.body, response.capture.length) == "CONFLICT"
               ? "DEVICE_OWNERSHIP_CONFLICT"
               : "PAIRING_FAILED");
    if (response.body != nullptr) {
        std::memset(response.body, 0, response.capture.length);
    }
    if (pairing_succeeded) {
        Lock lock;
        g_state.device_token = token;
        g_state.pairing_error.clear();
#if SPARK_WIFI_PROVISIONING_ONLY
        g_state.state = "DEVICE_READY";
#else
        g_state.state = "SYNCING";
#endif
    } else {
        Lock lock;
        g_state.state = "PENDING_BINDING";
        g_state.pairing_error = pairing_error;
    }
    std::fill(token.begin(), token.end(), '\0');
#if !SPARK_WIFI_PROVISIONING_ONLY
    if (pairing_succeeded) {
        g_post_pair_bootstrap.request();
        if (g_post_pair_bootstrap.take()) {
            sync_bootstrap();
            g_post_pair_bootstrap.complete();
        }
    }
    if (pairing_succeeded) {
        ESP_LOGI(
            kTag,
            "DEVICE_PAIR_SUCCESS httpStatus=%d token=stored-hidden stackHwmBytes=%lu",
            response.status,
            static_cast<unsigned long>(stack_hwm_bytes()));
    } else {
        ESP_LOGW(
            kTag,
            "DEVICE_PAIR_FAILED httpStatus=%d token=absent stackHwmBytes=%lu",
            response.status,
            static_cast<unsigned long>(stack_hwm_bytes()));
    }
#else
    bool request_is_current = false;
    {
        Lock lock;
        request_is_current =
            g_state.pairing_request_pending &&
            g_state.pairing_request_id == request_id;
        if (request_is_current) g_state.pairing_request_pending = false;
    }
    if (request_is_current) {
        const bool notified = notify_pairing_result(
            request_id,
            pairing_succeeded,
            pairing_succeeded ? nullptr : "配对码无效、已过期或后端不可用");
        if (pairing_succeeded) {
            ESP_LOGI(
                kTag,
                "DEVICE_PAIR_SUCCESS httpStatus=%d token=stored-hidden stackHwmBytes=%lu",
                response.status,
                static_cast<unsigned long>(stack_hwm_bytes()));
        } else {
            ESP_LOGW(
                kTag,
                "DEVICE_PAIR_FAILED httpStatus=%d token=absent stackHwmBytes=%lu",
                response.status,
                static_cast<unsigned long>(stack_hwm_bytes()));
        }
        if (pairing_succeeded && notified) {
            vTaskDelay(pdMS_TO_TICKS(400));
            Lock lock;
            if (g_state.verification_code != 0 &&
                !g_state.device_token.empty() && g_state.wifi_connected) {
                g_state.provisioning_success_ready = true;
            }
        }
    }
    {
        Lock lock;
        if (g_state.pairing_request_id == request_id) {
            g_state.pairing_request_id.clear();
        }
        g_state.pairing_task = nullptr;
    }
#endif
}

#if SPARK_WIFI_PROVISIONING_ONLY
void pair_task(void* parameter)
{
    ESP_LOGI(
        kTag,
        "DEVICE_PAIR_WORKER_START stackSizeBytes=%lu stackHwmBytes=%lu",
        static_cast<unsigned long>(kPairingTaskStackBytes),
        static_cast<unsigned long>(stack_hwm_bytes()));
    perform_pairing(static_cast<PairTaskRequest*>(parameter));
    vTaskDelete(nullptr);
}
#else
void connectivity_worker(void*)
{
    ESP_LOGI(
        kTag,
        "CONNECTIVITY_WORKER_START stackSizeBytes=%lu stackHwmBytes=%lu",
        static_cast<unsigned long>(kPairingTaskStackBytes),
        static_cast<unsigned long>(stack_hwm_bytes()));
    while (true) {
        const uint32_t notified = ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        PairTaskRequest* request = nullptr;
        if (notified != 0U) {
            Lock lock;
            request = g_state.pending_pair_request;
            g_state.pending_pair_request = nullptr;
            g_state.pairing_in_progress = request != nullptr;
        }
        if (request != nullptr) {
            ESP_LOGI(
                kTag,
                "DEVICE_PAIR_WORKER_START stackSizeBytes=%lu stackHwmBytes=%lu",
                static_cast<unsigned long>(kPairingTaskStackBytes),
                static_cast<unsigned long>(stack_hwm_bytes()));
            perform_pairing(request);
            {
                Lock lock;
                g_state.pairing_in_progress = false;
            }
            ESP_LOGI(kTag, "DEVICE_PAIR_WORKER_DONE stackHwmBytes=%lu",
                     static_cast<unsigned long>(stack_hwm_bytes()));
        }
        SharedNetworkWork shared_work = nullptr;
        void* shared_context = nullptr;
        {
            Lock lock;
            shared_work = g_shared_network_work;
            shared_context = g_shared_network_work_context;
        }
        if (shared_work != nullptr) {
            shared_work(shared_context);
        }
    }
}
#endif

void add_profiles(cJSON* data)
{
    cJSON* profiles = cJSON_AddArrayToObject(data, "profiles");
    Lock lock;
    for (std::size_t index = 0; index < g_state.profiles.size(); ++index) {
        cJSON* profile = cJSON_CreateObject();
        cJSON_AddStringToObject(profile, "ssid", g_state.profiles[index].ssid.c_str());
        cJSON_AddNumberToObject(profile, "priority", static_cast<double>(index));
        cJSON_AddItemToArray(profiles, profile);
    }
}

void add_status(cJSON* data)
{
    Lock lock;
    cJSON_AddStringToObject(data, "state", g_state.state.c_str());
    cJSON_AddBoolToObject(data, "wifiConnected", g_state.wifi_connected);
    cJSON_AddBoolToObject(data, "deviceTokenPresent", !g_state.device_token.empty());
    if (!g_state.pairing_error.empty()) {
        cJSON_AddStringToObject(data, "pairingError", g_state.pairing_error.c_str());
    }
    cJSON_AddStringToObject(data, "apiVersion",
                            g_state.api_version.empty() ? kApiVersion : g_state.api_version.c_str());
    if (g_state.catalog_version >= 0) {
        cJSON_AddNumberToObject(data, "catalogVersion", g_state.catalog_version);
    } else {
        cJSON_AddNullToObject(data, "catalogVersion");
    }
    cJSON_AddStringToObject(data, "plansVersion", g_state.plans_version.c_str());
    cJSON_AddStringToObject(data, "firmwareVersion", kFirmwareVersion);
    if (g_state.last_synced_at.empty()) {
        cJSON_AddNullToObject(data, "lastSyncedAt");
    } else {
        cJSON_AddStringToObject(data, "lastSyncedAt", g_state.last_synced_at.c_str());
    }
}

bool serialize_response(cJSON* response, char* output, std::size_t output_size)
{
    char* serialized = cJSON_PrintUnformatted(response);
    if (serialized == nullptr) return false;
    const std::size_t length = std::strlen(serialized);
    const bool fits = length + 1 <= output_size && length <= 500;
    if (fits) std::memcpy(output, serialized, length + 1);
    cJSON_free(serialized);
    return fits;
}

bool verification_valid(const char* value)
{
    if (value == nullptr) return false;
    char expected[8]{};
    {
        Lock lock;
        if (g_state.verification_code == 0 ||
            esp_timer_get_time() >= g_state.verification_expires_us) return false;
        std::snprintf(expected, sizeof(expected), "%06lu",
                      static_cast<unsigned long>(g_state.verification_code));
    }
    return std::strcmp(expected, value) == 0;
}

void fail(cJSON* response, const char* error, const char* message)
{
    cJSON_AddFalseToObject(response, "ok");
    cJSON_AddStringToObject(response, "error", error);
    cJSON_AddStringToObject(response, "message", message);
}

#if SPARK_WIFI_PROVISIONING_ONLY
bool password_failure_reason(std::uint8_t reason)
{
    return reason == WIFI_REASON_AUTH_FAIL ||
           reason == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT ||
           reason == WIFI_REASON_HANDSHAKE_TIMEOUT;
}

void clear_candidate_secret_locked()
{
    std::fill(
        g_state.provisioning_password.begin(),
        g_state.provisioning_password.end(),
        '\0');
    g_state.provisioning_password.clear();
}

bool commit_candidate_profile(const std::string& ssid)
{
    std::vector<WifiProfile> rollback;
    {
        Lock lock;
        if (g_state.provisioning_ssid != ssid ||
            g_state.provisioning_password.empty()) {
            return false;
        }
        rollback = g_state.profiles;
        auto existing = std::find_if(
            g_state.profiles.begin(), g_state.profiles.end(),
            [&ssid](const WifiProfile& profile) { return profile.ssid == ssid; });
        if (existing != g_state.profiles.end()) {
            g_state.profiles.erase(existing);
        }
        g_state.profiles.insert(
            g_state.profiles.begin(),
            WifiProfile{ssid, g_state.provisioning_password});
        if (g_state.profiles.size() > kMaxProfiles) {
            std::fill(
                g_state.profiles.back().password.begin(),
                g_state.profiles.back().password.end(),
                '\0');
            g_state.profiles.pop_back();
        }
    }
    const bool persisted = persist_profiles();
    if (!persisted) {
        {
            Lock lock;
            for (auto& profile : g_state.profiles) {
                std::fill(profile.password.begin(), profile.password.end(), '\0');
            }
            g_state.profiles = rollback;
        }
        if (!persist_profiles()) {
            ESP_LOGE(kTag, "WIFI_PROFILE_ROLLBACK_PERSIST_FAILED credentials=hidden");
        }
    }
    for (auto& profile : rollback) {
        std::fill(profile.password.begin(), profile.password.end(), '\0');
    }
    return persisted;
}

void restore_saved_profile_after_candidate()
{
    bool has_saved_profile = false;
    {
        Lock lock;
        has_saved_profile = !g_state.profiles.empty();
    }
    if (has_saved_profile) {
        connect_profile(0);
    } else {
        esp_wifi_disconnect();
    }
}

bool make_provisioning_response(
    const std::string& request_id,
    bool success,
    const std::string& ssid,
    bool token_present,
    std::uint8_t disconnect_reason,
    char* output,
    std::size_t output_size)
{
    cJSON* response = cJSON_CreateObject();
    if (response == nullptr) return false;
    cJSON_AddStringToObject(response, "requestId", request_id.c_str());
    if (success) {
        cJSON_AddTrueToObject(response, "ok");
        cJSON* data = cJSON_AddObjectToObject(response, "data");
        cJSON_AddStringToObject(
            data, "state", token_present ? "DEVICE_READY" : "WIFI_CONNECTED");
        cJSON_AddBoolToObject(data, "wifiConnected", true);
        cJSON_AddBoolToObject(data, "deviceTokenPresent", token_present);
        cJSON_AddStringToObject(data, "ssid", ssid.c_str());
    } else if (password_failure_reason(disconnect_reason)) {
        fail(response, "PASSWORD_INCORRECT", "Wi-Fi 密码不正确");
    } else {
        fail(response, "WIFI_GOT_IP_FAILED", "终端未能取得可用 IP");
    }
    const bool serialized = serialize_response(response, output, output_size);
    cJSON_Delete(response);
    return serialized;
}

void provisioning_wait_task(void*)
{
    ESP_LOGI(
        kTag,
        "WIFI_PROVISION_WORKER_START stackSizeBytes=%lu stackHwmBytes=%lu",
        static_cast<unsigned long>(kProvisioningTaskStackBytes),
        static_cast<unsigned long>(stack_hwm_bytes()));
    bool profile_committed = false;
    bool token_present = false;
    while (true) {
        std::string request_id;
        std::string expected_ssid;
        bool pending = false;
        bool connected = false;
        bool require_pairing = false;
        int64_t deadline_us = 0;
        std::uint8_t disconnect_reason = 0;
        {
            Lock lock;
            pending = g_state.provisioning_request_pending;
            request_id = g_state.provisioning_request_id;
            expected_ssid = g_state.provisioning_ssid;
            connected = g_state.wifi_connected;
            require_pairing = g_state.provisioning_requires_pairing;
            deadline_us = g_state.provisioning_deadline_us;
            disconnect_reason = g_state.last_disconnect_reason;
        }
        if (!pending) break;

        bool connected_to_requested_ssid = false;
        if (connected) {
            wifi_ap_record_t access_point{};
            if (esp_wifi_sta_get_ap_info(&access_point) == ESP_OK) {
                const auto* actual = reinterpret_cast<const char*>(access_point.ssid);
                const std::size_t actual_size = strnlen(actual, sizeof(access_point.ssid));
                connected_to_requested_ssid =
                    actual_size == expected_ssid.size() &&
                    std::memcmp(actual, expected_ssid.data(), actual_size) == 0;
            }
        }

        if (connected_to_requested_ssid && !profile_committed) {
            profile_committed = commit_candidate_profile(expected_ssid);
            if (profile_committed) {
                Lock lock;
                token_present = !g_state.device_token.empty();
            }
        }

        std::array<char, 501> response{};
        if (connected_to_requested_ssid && profile_committed &&
            make_provisioning_response(
                request_id, true, expected_ssid, token_present, 0,
                response.data(), response.size())) {
            if (!terminal_ble_notify_response(response.data())) {
                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }
            bool notification_is_current = false;
            {
                Lock lock;
                notification_is_current =
                    g_state.provisioning_request_pending &&
                    g_state.provisioning_request_id == request_id;
                if (notification_is_current) {
                    g_state.provisioning_request_pending = false;
                }
            }
            if (notification_is_current) {
                ESP_LOGI(kTag, "WIFI_PROVISION_CONNECTED ip=ready password=hidden");
                // Let the encrypted GATT notification leave the controller
                // before LocalApp disconnects and powers down BLE.
                vTaskDelay(pdMS_TO_TICKS(400));
                Lock lock;
                if (g_state.verification_code != 0 &&
                    g_state.provisioning_request_id == request_id) {
                    if (token_present && !require_pairing) {
                        g_state.provisioning_success_ready = true;
                    } else {
                        ESP_LOGI(
                            kTag,
                            "DEVICE_SETUP_CONTINUE token=%s pairingRequired=%s BLE=kept-on",
                            token_present ? "present" : "absent",
                            require_pairing ? "true" : "false");
                    }
                }
            }
            break;
        }

        if (esp_timer_get_time() >= deadline_us) {
            if (make_provisioning_response(
                    request_id, false, expected_ssid, false, disconnect_reason,
                    response.data(), response.size())) {
                terminal_ble_notify_response(response.data());
            }
            ESP_LOGW(
                kTag,
                "WIFI_PROVISION_FAILED reason=%s disconnectReason=%u password=hidden",
                password_failure_reason(disconnect_reason)
                    ? "PASSWORD_INCORRECT"
                    : "WIFI_GOT_IP_FAILED",
                static_cast<unsigned>(disconnect_reason));
            Lock lock;
            if (g_state.provisioning_request_id == request_id) {
                g_state.provisioning_request_pending = false;
            }
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    bool restore_saved_profile = false;
    {
        Lock lock;
        restore_saved_profile = !profile_committed;
        g_state.provisioning_request_id.clear();
        g_state.provisioning_ssid.clear();
        clear_candidate_secret_locked();
        g_state.provisioning_deadline_us = 0;
        g_state.provisioning_requires_pairing = false;
        g_state.provisioning_task = nullptr;
    }
    if (restore_saved_profile) restore_saved_profile_after_candidate();
    ESP_LOGI(
        kTag,
        "WIFI_PROVISION_WORKER_DONE stackHwmBytes=%lu",
        static_cast<unsigned long>(stack_hwm_bytes()));
    vTaskDelete(nullptr);
}

bool wait_for_provisioned_wifi(
    const std::string& request_id,
    const std::string& ssid,
    const std::string& password,
    bool require_pairing)
{
    Lock lock;
    if (g_state.provisioning_request_pending ||
        g_state.provisioning_task != nullptr) {
        return false;
    }
    g_state.provisioning_request_pending = true;
    g_state.provisioning_success_ready = false;
    g_state.provisioning_request_id = request_id;
    g_state.provisioning_ssid = ssid;
    g_state.provisioning_password = password;
    g_state.provisioning_requires_pairing = require_pairing;
    g_state.provisioning_deadline_us =
        esp_timer_get_time() + kWifiConnectTimeoutUs;
    const BaseType_t create_result = xTaskCreate(
            provisioning_wait_task,
            "spark_wifi_prov",
            kProvisioningTaskStackBytes,
            nullptr,
            6,
            &g_state.provisioning_task);
    log_task_memory(
        create_result == pdPASS
            ? "WIFI_PROVISION_TASK_CREATE"
            : "WIFI_PROVISION_TASK_CREATE_FAILED",
        create_result,
        kProvisioningTaskStackBytes);
    if (create_result != pdPASS) {
        g_state.provisioning_request_pending = false;
        g_state.provisioning_request_id.clear();
        g_state.provisioning_ssid.clear();
        clear_candidate_secret_locked();
        g_state.provisioning_deadline_us = 0;
        g_state.provisioning_requires_pairing = false;
        g_state.provisioning_task = nullptr;
        return false;
    }
    return true;
}
#endif

}  // namespace

TerminalConnectivity& terminal_connectivity()
{
    static TerminalConnectivity instance;
    return instance;
}

bool TerminalConnectivity::init()
{
    if (initialized_) return true;
    if (!init_network_only()) return false;
    if (!init_provisioning_only()) return false;
#if SPARK_WIFI_PROVISIONING_ONLY
    initialized_ = true;
#else
    g_connectivity_worker = xTaskCreateStatic(
        connectivity_worker,
        "spark_connectivity",
        kPairingTaskStackBytes,
        nullptr,
        5,
        g_connectivity_worker_stack,
        &g_connectivity_worker_tcb);
    const BaseType_t create_result =
        g_connectivity_worker == nullptr ? pdFAIL : pdPASS;
    log_task_memory(
        create_result == pdPASS
            ? "CONNECTIVITY_TASK_CREATE_STATIC"
            : "CONNECTIVITY_TASK_CREATE_STATIC_FAILED",
        create_result,
        kPairingTaskStackBytes);
    if (g_connectivity_worker == nullptr) {
        return false;
    }
    xTaskNotifyGive(g_connectivity_worker);
    initialized_ = true;
#endif
    ESP_LOGI(kTag, "device-v1 connectivity initialized; credentials are not logged");
    return true;
}

bool TerminalConnectivity::init_provisioning_only()
{
#if !SPARK_BLE_PROVISIONING
    return false;
#else
    if (ble_initialized_) return true;
    if (!network_initialized_ || !terminal_ble_init()) return false;
    ble_initialized_ = true;
    ESP_LOGI(kTag, "BLE Wi-Fi provisioner initialized; bootstrap worker remains off");
    return true;
#endif
}

bool TerminalConnectivity::init_network_only()
{
    if (network_initialized_) return true;
    g_state.mutex = xSemaphoreCreateMutex();
    if (g_state.mutex == nullptr) return false;
    esp_err_t nvs_result = nvs_flash_init();
    if (nvs_result == ESP_ERR_NVS_NO_FREE_PAGES || nvs_result == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        nvs_result = nvs_flash_init();
    }
    if (nvs_result != ESP_OK) return false;
    std::array<uint8_t, 6> mac{};
    ESP_ERROR_CHECK(esp_read_mac(mac.data(), ESP_MAC_WIFI_STA));
    char uid[32]{};
    std::snprintf(uid, sizeof(uid), "esp32s3-%02x%02x%02x%02x%02x%02x",
                  mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    g_state.device_uid = uid;
    load_local_state();
    start_wifi();
    network_initialized_ = true;
    ESP_LOGI(kTag, "network-only Wi-Fi STA initialized; BLE and bootstrap worker are off");
    return true;
}

bool TerminalConnectivity::wifi_connected() const
{
    if (!network_initialized_ || g_state.mutex == nullptr) return false;
    Lock lock;
    return g_state.wifi_connected;
}

bool TerminalConnectivity::has_wifi_profiles() const
{
    if (!network_initialized_ || g_state.mutex == nullptr) return false;
    Lock lock;
    return !g_state.profiles.empty();
}

bool TerminalConnectivity::has_device_token() const
{
    if (!network_initialized_ || g_state.mutex == nullptr) return false;
    Lock lock;
    return !g_state.device_token.empty();
}

bool TerminalConnectivity::enter_provisioning(
    char* device_name, std::size_t device_name_size,
    char* verification_code, std::size_t verification_code_size)
{
#if !SPARK_BLE_PROVISIONING
    (void) device_name;
    (void) device_name_size;
    (void) verification_code;
    (void) verification_code_size;
    return false;
#else
    if (!network_initialized_ || device_name_size < 8 || verification_code_size < 7 ||
        !init_provisioning_only()) return false;
    const std::uint32_t code = 100000U + esp_random() % 900000U;
    std::string suffix;
    {
        Lock lock;
        g_state.verification_code = code;
        g_state.verification_expires_us = esp_timer_get_time() + kProvisioningTtlUs;
#if SPARK_WIFI_PROVISIONING_ONLY
        g_state.provisioning_success_ready = false;
#endif
        suffix = g_state.device_uid.substr(g_state.device_uid.size() - 4);
    }
    std::snprintf(device_name, device_name_size, "Spark-%s", suffix.c_str());
    std::snprintf(verification_code, verification_code_size, "%06lu",
                  static_cast<unsigned long>(code));
    return terminal_ble_start_advertising(device_name, code);
#endif
}

void TerminalConnectivity::leave_provisioning()
{
    if (!network_initialized_ || g_state.mutex == nullptr) return;
    {
        Lock lock;
        g_state.verification_code = 0;
        g_state.verification_expires_us = 0;
#if SPARK_WIFI_PROVISIONING_ONLY
        g_state.provisioning_request_pending = false;
        g_state.provisioning_success_ready = false;
        g_state.pairing_request_pending = false;
        g_state.pairing_request_id.clear();
#endif
    }
#if SPARK_WIFI_PROVISIONING_ONLY
    // Give a deferred response task a bounded chance to leave its notify call
    // before the NimBLE host is stopped.
    for (int attempt = 0; attempt < 20; ++attempt) {
        bool task_finished = false;
        {
            Lock lock;
            task_finished = g_state.provisioning_task == nullptr;
        }
        if (task_finished) break;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
#endif
#if SPARK_BLE_PROVISIONING
    if (ble_initialized_) {
        if (terminal_ble_shutdown()) ble_initialized_ = false;
    }
#endif
}

bool TerminalConnectivity::consume_provisioning_success()
{
#if !SPARK_WIFI_PROVISIONING_ONLY
    return false;
#else
    if (!network_initialized_ || g_state.mutex == nullptr) return false;
    Lock lock;
    const bool ready = g_state.provisioning_success_ready;
    g_state.provisioning_success_ready = false;
    return ready;
#endif
}

bool TerminalConnectivity::provisioning_expired() const
{
#if !SPARK_WIFI_PROVISIONING_ONLY
    return false;
#else
    if (!network_initialized_ || g_state.mutex == nullptr) return false;
    Lock lock;
    return g_state.verification_code != 0 &&
           esp_timer_get_time() >= g_state.verification_expires_us;
#endif
}

bool TerminalConnectivity::shutdown_for_sleep()
{
    leave_provisioning();
    bool wifi_started = false;
    if (g_state.mutex != nullptr) {
        Lock lock;
        wifi_started = g_state.wifi_started;
        g_state.wifi_started = false;
        g_state.wifi_connected = false;
        g_state.wifi_scanning = false;
    }
    esp_err_t disconnect_result = ESP_OK;
    esp_err_t stop_result = ESP_OK;
    if (wifi_started) {
        disconnect_result = esp_wifi_disconnect();
        stop_result = esp_wifi_stop();
    }
    network_initialized_ = false;
    ESP_LOGI(
        kTag,
        "DEEP_SLEEP_WIFI_SHUTDOWN started=%s disconnect=%s stop=%s",
        wifi_started ? "true" : "false",
        esp_err_to_name(disconnect_result),
        esp_err_to_name(stop_result));
    return stop_result == ESP_OK;
}

bool TerminalConnectivity::start_wifi_scan()
{
    {
        Lock lock;
        if (!g_state.wifi_started || g_state.wifi_scanning) return false;
        g_state.wifi_scanning = true;
    }
    wifi_scan_config_t config{};
    config.show_hidden = false;
    const esp_err_t result = esp_wifi_scan_start(&config, false);
    if (result != ESP_OK) {
        Lock lock;
        g_state.wifi_scanning = false;
        ESP_LOGW(kTag, "WIFI_SCAN_START result=%s", esp_err_to_name(result));
        return false;
    }
    ESP_LOGI(kTag, "WIFI_SCAN_START async=true");
    return true;
}

WifiUiSnapshot TerminalConnectivity::wifi_ui_snapshot() const
{
    WifiUiSnapshot result{};
    std::vector<WifiProfile> profiles;
    std::vector<std::pair<std::string, std::int8_t>> scanned;
    {
        Lock lock;
        result.connected = g_state.wifi_connected;
        result.scanning = g_state.wifi_scanning;
        profiles = g_state.profiles;
        scanned = g_state.scanned_networks;
    }

    wifi_ap_record_t access_point{};
    if (result.connected && esp_wifi_sta_get_ap_info(&access_point) == ESP_OK) {
        std::snprintf(
            result.current_ssid, sizeof(result.current_ssid), "%s",
            reinterpret_cast<const char*>(access_point.ssid));
        result.rssi = access_point.rssi;
    }
    esp_netif_t* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ip_info{};
    if (netif != nullptr && esp_netif_get_ip_info(netif, &ip_info) == ESP_OK) {
        esp_ip4addr_ntoa(&ip_info.ip, result.ip, sizeof(result.ip));
    }

    auto append = [&](const std::string& ssid, bool saved, std::int8_t rssi) {
        if (ssid.empty() || result.network_count >= std::size(result.networks)) return;
        for (std::size_t index = 0U; index < result.network_count; ++index) {
            if (std::strcmp(result.networks[index].ssid, ssid.c_str()) == 0) return;
        }
        auto& network = result.networks[result.network_count++];
        std::snprintf(network.ssid, sizeof(network.ssid), "%s", ssid.c_str());
        network.saved = saved;
        network.connected = result.connected && ssid == result.current_ssid;
        network.rssi = network.connected ? result.rssi : rssi;
    };
    for (const auto& profile : profiles) append(profile.ssid, true, -127);
    for (const auto& entry : scanned) {
        const bool saved = std::any_of(
            profiles.begin(), profiles.end(),
            [&](const WifiProfile& profile) { return profile.ssid == entry.first; });
        append(entry.first, saved, entry.second);
    }
    for (auto& profile : profiles) {
        std::fill(profile.password.begin(), profile.password.end(), '\0');
    }
    return result;
}

bool TerminalConnectivity::connect_saved_network(const char* ssid)
{
    if (ssid == nullptr || ssid[0] == '\0') return false;
    std::size_t index = 0U;
    bool found = false;
    {
        Lock lock;
        for (; index < g_state.profiles.size(); ++index) {
            if (g_state.profiles[index].ssid == ssid) {
                found = true;
                break;
            }
        }
    }
    if (!found) return false;
    if (!start_wifi(true)) return false;
    connect_profile(index);
    ESP_LOGI(kTag, "WIFI_MANUAL_SWITCH ssid=%s credentials=hidden", ssid);
    return true;
}

bool TerminalConnectivity::register_shared_network_work(
    SharedNetworkWork work,
    void* context)
{
#if SPARK_WIFI_PROVISIONING_ONLY
    (void)work;
    (void)context;
    return false;
#else
    if (work == nullptr || context == nullptr || g_connectivity_worker == nullptr) {
        return false;
    }
    Lock lock;
    if (g_shared_network_work != nullptr &&
        (g_shared_network_work != work || g_shared_network_work_context != context)) {
        return false;
    }
    g_shared_network_work = work;
    g_shared_network_work_context = context;
    return true;
#endif
}

bool TerminalConnectivity::notify_shared_network_work()
{
#if SPARK_WIFI_PROVISIONING_ONLY
    return false;
#else
    if (g_connectivity_worker == nullptr) return false;
    xTaskNotifyGive(g_connectivity_worker);
    return true;
#endif
}

bool TerminalConnectivity::handle_command(
    const char* request, std::size_t request_size,
    char* response_output, std::size_t response_size)
{
    if (response_output == nullptr || response_size == 0) return false;
    response_output[0] = '\0';
    cJSON* request_json = cJSON_ParseWithLength(request, request_size);
    cJSON* response = cJSON_CreateObject();
    if (request_json == nullptr || response == nullptr) {
        cJSON_Delete(request_json);
        cJSON_Delete(response);
        return false;
    }
    const std::string request_id = json_string(request_json, "requestId");
    cJSON_AddStringToObject(response, "requestId", request_id.c_str());
    const std::string protocol = json_string(request_json, "protocol");
    const std::string operation = json_string(request_json, "op");
    const std::string verification = json_string(request_json, "verificationCode");
    ESP_LOGI(
        kTag,
        "BLE_COMMAND_RECEIVED type=%s stackHwmBytes=%lu",
        safe_command_type(operation),
        static_cast<unsigned long>(stack_hwm_bytes()));
    cJSON* data = nullptr;
    bool deferred = false;
    if (protocol != kApiVersion || request_id.empty() || operation.empty()) {
        fail(response, "PROTOCOL_MISMATCH", "device-v1 请求无效");
    } else if (!verification_valid(verification.c_str())) {
        fail(response, "VERIFICATION_FAILED", "屏幕配对码不一致或已过期");
#if SPARK_WIFI_PROVISIONING_ONLY
    } else if (operation != "wifi.list" && operation != "wifi.upsert" &&
               operation != "wifi.delete" && operation != "wifi.reorder" &&
               operation != "account.bind" && operation != "status") {
        fail(response, "PROTOCOL_MISMATCH", "本模式仅允许设备与 Wi-Fi 配网");
#endif
    } else if (operation == "wifi.list") {
        cJSON_AddTrueToObject(response, "ok");
        data = cJSON_AddObjectToObject(response, "data");
        add_profiles(data);
    } else if (operation == "wifi.upsert") {
        std::string ssid = json_string(request_json, "ssid");
        std::string password = json_string(request_json, "password");
#if SPARK_WIFI_PROVISIONING_ONLY
        cJSON* require_pairing_json =
            cJSON_GetObjectItemCaseSensitive(request_json, "requirePairing");
        const bool require_pairing = cJSON_IsTrue(require_pairing_json);
#endif
        const bool password_length_valid =
#if SPARK_WIFI_PROVISIONING_ONLY
            password.size() >= 8 && password.size() <= 63;
#else
            !password.empty() && password.size() <= 63;
#endif
        if (ssid.empty() || ssid.size() > 32 || !password_length_valid) {
            fail(response, "NETWORK_UNREACHABLE", "Wi-Fi 名称或密码长度无效");
        } else {
#if SPARK_WIFI_PROVISIONING_ONLY
            ESP_LOGI(
                kTag,
                "WIFI_PROVISION_START stackHwmBytes=%lu",
                static_cast<unsigned long>(stack_hwm_bytes()));
            if (!start_wifi(true)) {
                fail(response, "NETWORK_UNREACHABLE", "Wi-Fi STA 无法启动");
            } else if (!wait_for_provisioned_wifi(
                           request_id, ssid, password, require_pairing)) {
                fail(response, "NETWORK_UNREACHABLE", "已有配网请求正在处理");
            } else if (!connect_candidate(ssid, password)) {
                {
                    Lock lock;
                    g_state.provisioning_request_pending = false;
                }
                fail(response, "NETWORK_UNREACHABLE", "候选 Wi-Fi 无法开始连接");
            } else {
                deferred = true;
                ESP_LOGI(
                    kTag,
                    "WIFI_PROVISION_CANDIDATE awaiting=GOT_IP oldProfiles=preserved password=hidden");
            }
            std::fill(password.begin(), password.end(), '\0');
#else
            bool full = false;
            {
                Lock lock;
                auto existing = std::find_if(g_state.profiles.begin(), g_state.profiles.end(),
                    [&ssid](const WifiProfile& profile) { return profile.ssid == ssid; });
                if (existing != g_state.profiles.end()) {
                    existing->password = password;
                } else if (g_state.profiles.size() >= kMaxProfiles) {
                    full = true;
                } else {
                    g_state.profiles.push_back({ssid, password});
                }
                if (!full) g_state.state = "PENDING_BINDING";
            }
            std::fill(password.begin(), password.end(), '\0');
            if (full) {
                fail(response, "PROFILE_LIMIT_REACHED", "终端已保存 5 个网络");
            } else if (!persist_profiles()) {
                fail(response, "NETWORK_UNREACHABLE", "网络配置无法保存");
            } else {
                start_wifi();
                connect_profile(0);
                cJSON_AddTrueToObject(response, "ok");
                data = cJSON_AddObjectToObject(response, "data");
                add_profiles(data);
            }
#endif
        }
    } else if (operation == "wifi.delete") {
        std::string ssid = json_string(request_json, "ssid");
        {
            Lock lock;
            g_state.profiles.erase(
                std::remove_if(g_state.profiles.begin(), g_state.profiles.end(),
                    [&ssid](const WifiProfile& profile) { return profile.ssid == ssid; }),
                g_state.profiles.end());
            if (g_state.profiles.empty()) g_state.state = "PENDING_PROVISIONING";
        }
        persist_profiles();
        cJSON_AddTrueToObject(response, "ok");
        data = cJSON_AddObjectToObject(response, "data");
        add_profiles(data);
    } else if (operation == "wifi.reorder") {
        cJSON* ssids = cJSON_GetObjectItemCaseSensitive(request_json, "ssids");
        bool valid = cJSON_IsArray(ssids) && cJSON_GetArraySize(ssids) <= 5;
        std::vector<WifiProfile> reordered;
        if (valid) {
            Lock lock;
            cJSON* item = nullptr;
            cJSON_ArrayForEach(item, ssids) {
                if (!cJSON_IsString(item)) { valid = false; break; }
                auto found = std::find_if(g_state.profiles.begin(), g_state.profiles.end(),
                    [item](const WifiProfile& profile) {
                        return profile.ssid == item->valuestring;
                    });
                if (found == g_state.profiles.end()) { valid = false; break; }
                reordered.push_back(*found);
            }
            if (reordered.size() != g_state.profiles.size()) valid = false;
            if (valid) g_state.profiles = reordered;
        }
        if (!valid || !persist_profiles()) {
            fail(response, "NETWORK_UNREACHABLE", "网络顺序无效");
        } else {
            cJSON_AddTrueToObject(response, "ok");
            data = cJSON_AddObjectToObject(response, "data");
            add_profiles(data);
        }
    } else if (operation == "account.bind") {
        std::string code = json_string(request_json, "pairingCode");
        bool online = false;
        {
            Lock lock;
            online = g_state.wifi_connected;
        }
        if (code.empty() || code.size() > 64 || !online) {
            fail(response, "NETWORK_UNREACHABLE", "请先让小台子连接 Wi-Fi");
        } else {
            {
                Lock lock;
                g_state.pairing_error.clear();
            }
#if SPARK_WIFI_PROVISIONING_ONLY
            bool pairing_busy = false;
            {
                Lock lock;
                pairing_busy = g_state.pairing_request_pending ||
                               g_state.pairing_task != nullptr;
            }
            auto* task_request = pairing_busy
                ? nullptr
                : new (std::nothrow) PairTaskRequest{std::move(code), request_id};
            if (task_request == nullptr) {
                fail(
                    response,
                    pairing_busy ? "PAIRING_BUSY" : "NETWORK_UNREACHABLE",
                    pairing_busy ? "已有设备配对请求正在处理" : "无法启动账号绑定");
            } else {
                {
                    Lock lock;
                    g_state.pairing_request_pending = true;
                    g_state.pairing_request_id = request_id;
                }
                const BaseType_t create_result = xTaskCreate(
                        pair_task, "spark_pair", kPairingTaskStackBytes,
                        task_request, 6, nullptr);
                log_task_memory(
                    create_result == pdPASS
                        ? "DEVICE_PAIR_TASK_CREATE"
                        : "DEVICE_PAIR_TASK_CREATE_FAILED",
                    create_result,
                    kPairingTaskStackBytes);
                if (create_result != pdPASS) {
                    delete task_request;
                    Lock lock;
                    g_state.pairing_request_pending = false;
                    g_state.pairing_request_id.clear();
                    fail(response, "NETWORK_UNREACHABLE", "无法启动账号绑定");
                } else {
                    deferred = true;
                    ESP_LOGI(
                        kTag,
                        "DEVICE_PAIR_START code=hidden token=not-logged stackHwmBytes=%lu",
                        static_cast<unsigned long>(stack_hwm_bytes()));
                }
            }
#else
            auto* task_request =
                new (std::nothrow) PairTaskRequest{std::move(code), {}};
            bool pairing_busy = false;
            if (task_request != nullptr) {
                Lock lock;
                pairing_busy = g_state.pending_pair_request != nullptr ||
                               g_state.pairing_in_progress;
                if (!pairing_busy) {
                    g_state.pending_pair_request = task_request;
                }
            }
            if (task_request == nullptr || pairing_busy ||
                g_connectivity_worker == nullptr) {
                if (task_request != nullptr && !pairing_busy) {
                    Lock lock;
                    if (g_state.pending_pair_request == task_request) {
                        g_state.pending_pair_request = nullptr;
                    }
                }
                delete task_request;
                fail(
                    response,
                    pairing_busy ? "PAIRING_BUSY" : "NETWORK_UNREACHABLE",
                    pairing_busy ? "已有设备配对请求正在处理" : "无法排队账号绑定");
            } else {
                xTaskNotifyGive(g_connectivity_worker);
                ESP_LOGI(
                    kTag,
                    "DEVICE_PAIR_QUEUED worker=static-internal stackBytes=%lu",
                    static_cast<unsigned long>(kPairingTaskStackBytes));
                cJSON_AddTrueToObject(response, "ok");
                data = cJSON_AddObjectToObject(response, "data");
                cJSON_AddStringToObject(data, "state", "SYNCING");
            }
#endif
        }
    } else if (operation == "status") {
        cJSON_AddTrueToObject(response, "ok");
        data = cJSON_AddObjectToObject(response, "data");
        add_status(data);
    } else {
        fail(response, "PROTOCOL_MISMATCH", "不支持的小台子命令");
    }
    const bool ok = deferred ||
        serialize_response(response, response_output, response_size);
    cJSON_Delete(response);
    cJSON_Delete(request_json);
    return ok;
}

}  // namespace spark::connectivity
