#include "connectivity/terminal_ble.h"

#include <array>
#include <cstring>
#include <new>

#include "connectivity/terminal_connectivity.h"

#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "os/os_mbuf.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

extern "C" void ble_store_config_init(void);

namespace spark::connectivity {
namespace {

constexpr char kTag[] = "spark_terminal_ble";
constexpr std::size_t kMaxMessage = 500;
constexpr UBaseType_t kCommandQueueLength = 4;
constexpr uint32_t kCommandWorkerStackBytes = 8192;

struct PendingCommand {
    uint16_t connection_handle = BLE_HS_CONN_HANDLE_NONE;
    uint16_t length = 0;
    std::array<char, kMaxMessage + 1> payload{};
};

// NimBLE stores 128-bit UUID bytes in little-endian order.
const ble_uuid128_t kServiceUuid = BLE_UUID128_INIT(
    0x31, 0x4b, 0x52, 0x41, 0x50, 0x53, 0x45, 0x8f,
    0x53, 0x4f, 0x56, 0x6b, 0x01, 0x00, 0x31, 0x7a);
const ble_uuid128_t kCommandUuid = BLE_UUID128_INIT(
    0x31, 0x4b, 0x52, 0x41, 0x50, 0x53, 0x45, 0x8f,
    0x53, 0x4f, 0x56, 0x6b, 0x02, 0x00, 0x31, 0x7a);
const ble_uuid128_t kResponseUuid = BLE_UUID128_INIT(
    0x31, 0x4b, 0x52, 0x41, 0x50, 0x53, 0x45, 0x8f,
    0x53, 0x4f, 0x56, 0x6b, 0x03, 0x00, 0x31, 0x7a);

uint16_t g_response_handle = 0;
uint16_t g_connection_handle = BLE_HS_CONN_HANDLE_NONE;
uint8_t g_own_address_type = BLE_OWN_ADDR_PUBLIC;
uint32_t g_passkey = 0;
bool g_initialized = false;
bool g_advertising_requested = false;
QueueHandle_t g_command_queue = nullptr;
TaskHandle_t g_command_worker = nullptr;

void advertise();

uint32_t stack_hwm_bytes()
{
    return static_cast<uint32_t>(uxTaskGetStackHighWaterMark(nullptr));
}

bool notify_response_for_connection(uint16_t connection_handle, const char* response)
{
    if (!g_initialized || response == nullptr || response[0] == '\0' ||
        connection_handle == BLE_HS_CONN_HANDLE_NONE ||
        connection_handle != g_connection_handle || g_response_handle == 0) {
        return false;
    }
    const std::size_t length = std::strlen(response);
    if (length > kMaxMessage) return false;
    os_mbuf* notification = ble_hs_mbuf_from_flat(response, length);
    if (notification == nullptr) return false;
    const bool notified = ble_gatts_notify_custom(
        connection_handle, g_response_handle, notification) == 0;
    ESP_LOGI(
        kTag,
        "BLE_NOTIFY_RESPONSE result=%s stackHwmBytes=%lu",
        notified ? "success" : "failed",
        static_cast<unsigned long>(stack_hwm_bytes()));
    return notified;
}

void command_worker(void*)
{
    ESP_LOGI(
        kTag,
        "BLE_COMMAND_WORKER_START stackSizeBytes=%lu stackHwmBytes=%lu",
        static_cast<unsigned long>(kCommandWorkerStackBytes),
        static_cast<unsigned long>(stack_hwm_bytes()));
    while (true) {
        PendingCommand* command = nullptr;
        if (xQueueReceive(g_command_queue, &command, portMAX_DELAY) != pdTRUE ||
            command == nullptr) {
            continue;
        }
        const uint16_t connection_handle = command->connection_handle;
        std::array<char, kMaxMessage + 1> response{};
        const bool handled = terminal_connectivity().handle_command(
            command->payload.data(), command->length,
            response.data(), response.size());
        std::memset(command->payload.data(), 0, command->payload.size());
        delete command;

        if (!handled) {
            ESP_LOGW(
                kTag,
                "BLE_COMMAND_PROCESS_FAILED stackHwmBytes=%lu",
                static_cast<unsigned long>(stack_hwm_bytes()));
            continue;
        }
        if (response[0] != '\0') {
            notify_response_for_connection(connection_handle, response.data());
        }
        std::memset(response.data(), 0, response.size());
        ESP_LOGI(
            kTag,
            "BLE_COMMAND_DONE stackHwmBytes=%lu",
            static_cast<unsigned long>(stack_hwm_bytes()));
    }
}

bool ensure_command_worker()
{
    if (g_command_queue != nullptr && g_command_worker != nullptr) return true;
    if (g_command_queue == nullptr) {
        g_command_queue = xQueueCreate(kCommandQueueLength, sizeof(PendingCommand*));
    }
    if (g_command_queue == nullptr) return false;
    if (xTaskCreate(
            command_worker,
            "spark_ble_cmd",
            kCommandWorkerStackBytes,
            nullptr,
            6,
            &g_command_worker) != pdPASS) {
        vQueueDelete(g_command_queue);
        g_command_queue = nullptr;
        g_command_worker = nullptr;
        return false;
    }
    return true;
}

int command_access(uint16_t connection_handle, uint16_t,
                   ble_gatt_access_ctxt* context, void*)
{
    if (context->op != BLE_GATT_ACCESS_OP_WRITE_CHR) {
        return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
    }
    const uint16_t length = OS_MBUF_PKTLEN(context->om);
    if (length == 0 || length > kMaxMessage) {
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }
    auto* command = new (std::nothrow) PendingCommand{};
    if (command == nullptr) return BLE_ATT_ERR_INSUFFICIENT_RES;
    uint16_t copied = 0;
    if (ble_hs_mbuf_to_flat(
            context->om, command->payload.data(), kMaxMessage, &copied) != 0) {
        delete command;
        return BLE_ATT_ERR_UNLIKELY;
    }
    command->connection_handle = connection_handle;
    command->length = copied;
    command->payload[copied] = '\0';
    if (g_command_queue == nullptr ||
        xQueueSend(g_command_queue, &command, 0) != pdTRUE) {
        std::memset(command->payload.data(), 0, command->payload.size());
        delete command;
        ESP_LOGW(
            kTag,
            "BLE_COMMAND_QUEUE_FULL stackHwmBytes=%lu",
            static_cast<unsigned long>(stack_hwm_bytes()));
        return BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    ESP_LOGI(
        kTag,
        "BLE_COMMAND_QUEUED bytes=%u stackHwmBytes=%lu",
        static_cast<unsigned>(copied),
        static_cast<unsigned long>(stack_hwm_bytes()));
    return 0;
}

int response_access(uint16_t, uint16_t, ble_gatt_access_ctxt*, void*)
{
    return BLE_ATT_ERR_READ_NOT_PERMITTED;
}

const ble_gatt_svc_def kServices[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &kServiceUuid.u,
        .characteristics = (ble_gatt_chr_def[]) {
            {
                .uuid = &kCommandUuid.u,
                .access_cb = command_access,
                .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_ENC,
            },
            {
                .uuid = &kResponseUuid.u,
                .access_cb = response_access,
                .flags = BLE_GATT_CHR_F_NOTIFY | BLE_GATT_CHR_F_READ_ENC,
                .val_handle = &g_response_handle,
            },
            {0},
        },
    },
    {0},
};

int gap_event(ble_gap_event* event, void*)
{
    switch (event->type) {
        case BLE_GAP_EVENT_CONNECT:
            if (event->connect.status == 0) {
                g_connection_handle = event->connect.conn_handle;
                ESP_LOGI(
                    kTag,
                    "BLE_CONNECTED stackHwmBytes=%lu",
                    static_cast<unsigned long>(stack_hwm_bytes()));
                ESP_LOGI(
                    kTag,
                    "BLE_SECURITY_START stackHwmBytes=%lu",
                    static_cast<unsigned long>(stack_hwm_bytes()));
                const int security_result = ble_gap_security_initiate(g_connection_handle);
                if (security_result != 0) {
                    ESP_LOGE(kTag, "BLE_SECURITY_START_FAILED rc=%d", security_result);
                }
            } else if (g_advertising_requested) {
                advertise();
            }
            return 0;
        case BLE_GAP_EVENT_DISCONNECT:
            ESP_LOGW(
                kTag,
                "BLE_DISCONNECTED reason=%d stackHwmBytes=%lu",
                event->disconnect.reason,
                static_cast<unsigned long>(stack_hwm_bytes()));
            g_connection_handle = BLE_HS_CONN_HANDLE_NONE;
            if (g_advertising_requested) advertise();
            return 0;
        case BLE_GAP_EVENT_ADV_COMPLETE:
            if (g_advertising_requested) advertise();
            return 0;
        case BLE_GAP_EVENT_PASSKEY_ACTION: {
            if (event->passkey.params.action != BLE_SM_IOACT_DISP || g_passkey == 0) {
                return BLE_HS_ENOTSUP;
            }
            ble_sm_io io{};
            io.action = BLE_SM_IOACT_DISP;
            io.passkey = g_passkey;
            return ble_sm_inject_io(event->passkey.conn_handle, &io);
        }
        case BLE_GAP_EVENT_ENC_CHANGE: {
            ble_gap_conn_desc description{};
            const bool secure =
                event->enc_change.status == 0 &&
                ble_gap_conn_find(event->enc_change.conn_handle, &description) == 0 &&
                description.sec_state.encrypted && description.sec_state.authenticated;
            if (secure) {
                ESP_LOGI(
                    kTag,
                    "BLE_SECURITY_OK stackHwmBytes=%lu",
                    static_cast<unsigned long>(stack_hwm_bytes()));
            } else {
                ESP_LOGW(
                    kTag,
                    "BLE_SECURITY_FAILED status=%d stackHwmBytes=%lu",
                    event->enc_change.status,
                    static_cast<unsigned long>(stack_hwm_bytes()));
            }
            return 0;
        }
        case BLE_GAP_EVENT_REPEAT_PAIRING: {
            ble_gap_conn_desc description{};
            if (ble_gap_conn_find(event->repeat_pairing.conn_handle, &description) == 0) {
                ble_store_util_delete_peer(&description.peer_id_addr);
            }
            return BLE_GAP_REPEAT_PAIRING_RETRY;
        }
        default:
            return 0;
    }
}

void advertise()
{
    if (!g_advertising_requested || ble_gap_adv_active()) return;
    ble_hs_adv_fields fields{};
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.uuids128 = const_cast<ble_uuid128_t*>(&kServiceUuid);
    fields.num_uuids128 = 1;
    fields.uuids128_is_complete = 1;
    const int fields_result = ble_gap_adv_set_fields(&fields);
    if (fields_result != 0) {
        ESP_LOGE(kTag, "BLE advertising fields failed rc=%d", fields_result);
        return;
    }

    // A legacy advertisement only has 31 bytes. Keep the 128-bit service UUID
    // in the advertisement and place the user-facing name in scan response.
    ble_hs_adv_fields response_fields{};
    const char* name = ble_svc_gap_device_name();
    response_fields.name = reinterpret_cast<uint8_t*>(const_cast<char*>(name));
    response_fields.name_len = static_cast<uint8_t>(std::strlen(name));
    response_fields.name_is_complete = 1;
    const int response_result = ble_gap_adv_rsp_set_fields(&response_fields);
    if (response_result != 0) {
        ESP_LOGE(kTag, "BLE scan response fields failed rc=%d", response_result);
        return;
    }
    ble_gap_adv_params parameters{};
    parameters.conn_mode = BLE_GAP_CONN_MODE_UND;
    parameters.disc_mode = BLE_GAP_DISC_MODE_GEN;
    const int result = ble_gap_adv_start(
        g_own_address_type, nullptr, BLE_HS_FOREVER, &parameters, gap_event, nullptr);
    if (result != 0) ESP_LOGE(kTag, "BLE advertising failed rc=%d", result);
}

void on_sync()
{
    ble_hs_id_infer_auto(0, &g_own_address_type);
    advertise();
}

void host_task(void*)
{
    ESP_LOGI(
        kTag,
        "NIMBLE_HOST_START stackSizeBytes=%u stackHwmBytes=%lu",
        static_cast<unsigned>(CONFIG_BT_NIMBLE_HOST_TASK_STACK_SIZE),
        static_cast<unsigned long>(stack_hwm_bytes()));
    nimble_port_run();
    nimble_port_freertos_deinit();
}

}  // namespace

bool terminal_ble_init()
{
    if (g_initialized) return true;
    if (nimble_port_init() != ESP_OK) return false;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    if (ble_gatts_count_cfg(kServices) != 0 || ble_gatts_add_svcs(kServices) != 0) {
        return false;
    }
    if (!ensure_command_worker()) return false;
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_DISP_ONLY;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ::ble_store_config_init();
    nimble_port_freertos_init(host_task);
    g_initialized = true;
    return true;
}

bool terminal_ble_start_advertising(const char* device_name, uint32_t verification_code)
{
    if (!g_initialized || device_name == nullptr || verification_code < 100000U ||
        verification_code > 999999U) return false;
    g_passkey = verification_code;
    ble_svc_gap_device_name_set(device_name);
    g_advertising_requested = true;
    advertise();
    return true;
}

bool terminal_ble_notify_response(const char* response)
{
    return notify_response_for_connection(g_connection_handle, response);
}

void terminal_ble_stop_advertising()
{
    g_advertising_requested = false;
    g_passkey = 0;
    if (ble_gap_adv_active()) ble_gap_adv_stop();
    if (g_connection_handle != BLE_HS_CONN_HANDLE_NONE) {
        ble_gap_terminate(g_connection_handle, BLE_ERR_REM_USER_CONN_TERM);
    }
}

bool terminal_ble_shutdown()
{
    if (!g_initialized) return true;
    terminal_ble_stop_advertising();
    const int stop_result = nimble_port_stop();
    if (stop_result != 0) {
        ESP_LOGE(kTag, "BLE host stop failed rc=%d", stop_result);
        return false;
    }
    const esp_err_t deinit_result = nimble_port_deinit();
    if (deinit_result != ESP_OK) {
        ESP_LOGE(kTag, "BLE deinit failed err=%s", esp_err_to_name(deinit_result));
        return false;
    }
    g_response_handle = 0;
    g_connection_handle = BLE_HS_CONN_HANDLE_NONE;
    g_own_address_type = BLE_OWN_ADDR_PUBLIC;
    g_passkey = 0;
    g_initialized = false;
    ESP_LOGI(kTag, "BLE provisioning radio stopped");
    return true;
}

}  // namespace spark::connectivity
