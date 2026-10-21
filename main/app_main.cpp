#include "board_config.h"
#include "app/local_app.h"
#include "app/local_fixture.h"
#include "diagnostics/buttons_diag.h"
#include "diagnostics/ec11_diag.h"
#include "lcd/lcd_display.h"
#include "ui/ui.h"
#include "ui/ui_demo.h"

#if SPARK_AUDIO_LOOPBACK_DIAG
#include "diagnostics/audio_loopback_diag.h"
#endif

#if SPARK_MIC_DIAG
#include "diagnostics/mic_diag.h"
#endif

#if SPARK_AUDIO_DIAG
#include "diagnostics/audio_diag.h"
#endif

#if SPARK_BLE_PROVISIONING || SPARK_LOCAL_INTERACTIVE
#include "connectivity/terminal_connectivity.h"
#endif

#if SPARK_DEVICE_API || SPARK_LOCAL_INTERACTIVE
#include "network/device_api_provider.h"
#endif

#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_psram.h"
#include "esp_rom_sys.h"
#include "esp_system.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

namespace {

constexpr char kTag[] = "spark_terminal";

static_assert(
    CONFIG_ESP_MAIN_TASK_STACK_SIZE >= 8192,
    "Spark full-page rendering requires an 8 KiB main-task stack");

const char* reset_reason_name(esp_reset_reason_t reason)
{
    switch (reason) {
        case ESP_RST_POWERON: return "POWERON";
        case ESP_RST_EXT: return "EXTERNAL_PIN";
        case ESP_RST_SW: return "SOFTWARE";
        case ESP_RST_PANIC: return "PANIC";
        case ESP_RST_INT_WDT: return "INT_WDT";
        case ESP_RST_TASK_WDT: return "TASK_WDT";
        case ESP_RST_WDT: return "OTHER_WDT";
        case ESP_RST_DEEPSLEEP: return "DEEPSLEEP";
        case ESP_RST_BROWNOUT: return "BROWNOUT";
        case ESP_RST_SDIO: return "SDIO";
        case ESP_RST_USB: return "USB";
        case ESP_RST_JTAG: return "JTAG";
        case ESP_RST_EFUSE: return "EFUSE";
        case ESP_RST_PWR_GLITCH: return "POWER_GLITCH";
        case ESP_RST_CPU_LOCKUP: return "CPU_LOCKUP";
        case ESP_RST_UNKNOWN:
        default: return "UNKNOWN";
    }
}

void log_main_stack_hwm(const char* stage)
{
    ESP_LOGI(
        kTag,
        "MAIN_STACK_HWM stage=%s bytes=%u configured=%u",
        stage,
        static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)),
        static_cast<unsigned>(CONFIG_ESP_MAIN_TASK_STACK_SIZE));
}

}  // namespace

extern "C" void app_main(void)
{
    const esp_reset_reason_t reset_reason = esp_reset_reason();
    ESP_LOGW(
        kTag,
        "BOOT_RESET_REASON code=%d name=%s free8=%u min8=%u "
        "psramInitialized=%s psramSize=%u freePsram=%u largestPsram=%u",
        static_cast<int>(reset_reason),
        reset_reason_name(reset_reason),
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_8BIT)),
        static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT)),
        esp_psram_is_initialized() ? "true" : "false",
        static_cast<unsigned>(
            esp_psram_is_initialized() ? esp_psram_get_size() : 0U),
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)),
        static_cast<unsigned>(
            heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM)));
#if SPARK_AUDIO_LOOPBACK_DIAG
    // run_audio_loopback_diag() mutes AMP_SD before emitting its first log.
    spark::diagnostics::run_audio_loopback_diag();
#elif SPARK_MIC_DIAG
    ESP_LOGI(kTag, "Spark terminal MIC_DIAG");
    spark::diagnostics::run_mic_diag();
#elif SPARK_AUDIO_DIAG
    // run_audio_diag() mutes AMP_SD before emitting its first log line.
    spark::diagnostics::run_audio_diag();
#elif SPARK_EC11_DIAG
    ESP_LOGI(kTag, "Spark terminal EC11_DIAG");
    spark::diagnostics::run_ec11_diag();
#elif SPARK_BUTTON_DIAG
    ESP_LOGI(kTag, "Spark terminal BUTTON_DIAG");
    spark::diagnostics::run_buttons_diag();
#else
#if SPARK_DEVICE_API
    ESP_LOGI(kTag, "Spark terminal DEVICE_API (read-only H5 integration)");
#elif SPARK_LOCAL_INTERACTIVE
    ESP_LOGI(kTag, "Spark terminal LOCAL_INTERACTIVE");
#else
    ESP_LOGI(kTag, "Spark terminal UI_DEMO");
#endif
    esp_rom_printf(
        "board=%s pcb=%s module=%s\n",
        spark::board::kBoardName,
        spark::board::kPcbRevision,
        spark::board::kModule);

    static spark::lcd::LcdDisplay display;
    log_main_stack_hwm("before_lcd_init");
    esp_rom_printf("BOOT_A\n");
    ESP_ERROR_CHECK(display.init());
    esp_rom_printf("BOOT_B\n");
    log_main_stack_hwm("after_lcd_init");

    static spark::ui::Ui ui(display);
    if (!ui.init()) {
        ESP_LOGE(kTag, "UI initialization failed");
        return;
    }
    log_main_stack_hwm("after_ui_init");

#if SPARK_DEVICE_API
#if SPARK_BLE_PROVISIONING
    if (!spark::connectivity::terminal_connectivity().init()) {
        ESP_LOGE(kTag, "device-v1 BLE/connectivity initialization failed");
        return;
    }
#endif
    static spark::network::DeviceApiProvider provider;
    if (!provider.start()) {
        ESP_LOGE(kTag, "DEVICE_API task initialization failed");
        return;
    }
    static spark::app::LocalApp app(ui, provider);
    app.run();
#elif SPARK_LOCAL_INTERACTIVE
    // NVS-backed Wi-Fi starts first. Business data uses the event-driven
    // device-v1 provider; the FIXTURE flag remains voice-provider-only.
    if (!spark::connectivity::terminal_connectivity().init_network_only()) {
        ESP_LOGE(kTag, "LOCAL_INTERACTIVE network-only initialization failed");
    }
    log_main_stack_hwm("after_connectivity_init");
    log_main_stack_hwm("before_data_sync_init");
    static spark::network::DeviceApiProvider provider;
    if (!provider.start()) {
        ESP_LOGE(kTag, "terminal sync task initialization failed");
        return;
    }
    log_main_stack_hwm("after_data_sync_init");
    // LocalApp owns the LOCAL_INTERACTIVE voice capture scratch frame array.
    // Keep this long-lived product object out of the 3584-byte main task stack.
    log_main_stack_hwm("before_local_app_construction");
    static spark::app::LocalApp app(ui, provider);
    log_main_stack_hwm("after_local_app_construction");
    app.run();
#else
    // Visual acceptance loop. It deliberately demonstrates every page without
    // pretending to be the product state machine or a real online AI session.
    spark::ui::UiDemo demo(ui);
    demo.run();
#endif
#endif
}
