set(SPARK_FIRMWARE_MODE "LOCAL_INTERACTIVE" CACHE STRING "Spark firmware mode")
set_property(CACHE SPARK_FIRMWARE_MODE PROPERTY STRINGS
    LOCAL_INTERACTIVE
    DEVICE_API
    UI_DEMO
    EC11_DIAG
    BUTTON_DIAG
    AUDIO_DIAG
    MIC_DIAG
    AUDIO_LOOPBACK_DIAG)

# LOCAL_INTERACTIVE uses the configure timestamp only until device-v1 supplies
# serverTime. Business sync/focus writes are event-driven, while the voice
# FIXTURE selection remains independent from the business data source.
string(TIMESTAMP SPARK_BUILD_EPOCH_UTC "%s" UTC)

set(SPARK_ACTIVITY_CATALOG_JSON
    "${CMAKE_CURRENT_LIST_DIR}/../../spark_backend/docs/study-terminal-activity-catalog.json")
set(SPARK_ACTIVITY_CATALOG_GENERATOR
    "${CMAKE_CURRENT_LIST_DIR}/../tools/generate_activity_catalog.py")
set(SPARK_ACTIVITY_CATALOG_GENERATED
    "${CMAKE_CURRENT_LIST_DIR}/data/activity_catalog_generated.inc")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${SPARK_ACTIVITY_CATALOG_JSON}"
    "${SPARK_ACTIVITY_CATALOG_GENERATOR}")
execute_process(
    COMMAND "${PYTHON}" "${SPARK_ACTIVITY_CATALOG_GENERATOR}"
            "${SPARK_ACTIVITY_CATALOG_JSON}" "${SPARK_ACTIVITY_CATALOG_GENERATED}"
    RESULT_VARIABLE SPARK_ACTIVITY_CATALOG_RESULT)
if(NOT SPARK_ACTIVITY_CATALOG_RESULT EQUAL 0)
    message(FATAL_ERROR "Failed to generate Firmware activity catalog")
endif()

set(SPARK_MAIN_SRCS
        "app_main.cpp"
        "app/app_state.cpp"
        "app/alarm_model.cpp"
        "app/alarm_store.cpp"
        "app/brightness_store.cpp"
        "app/deep_sleep_model.cpp"
        "app/deep_sleep_runtime.cpp"
        "app/focus_outbox_model.cpp"
        "app/local_clock.cpp"
        "app/local_app.cpp"
        "app/local_fixture.cpp"
        "app/terminal_sync_model.cpp"
        "app/timer_model.cpp"
        "app/timer_store.cpp"
        "app/voice_volume_store.cpp"
        "app/weekly_stats.cpp"
        "data/activity_catalog.cpp"
        "input/buttons.cpp"
        "input/ec11.cpp"
        "diagnostics/buttons_diag.cpp"
        "diagnostics/ec11_diag.cpp"
        "power/battery_model.cpp"
        "power/battery_manager.cpp"
        "lcd/lcd_display.cpp"
        "ui/ui.cpp"
        "ui/ui_demo.cpp"
        "ui/canvas.cpp"
        "ui/font.cpp"
        "ui/schedule_layout.cpp"
        "ui/text_viewport.cpp"
        "ui/weekly_summary.cpp"
        "ui/assets/spark_logo_data.cpp"
        "ui/assets/ui_font_data.cpp"
        "ui/assets/ui_font_cjk18_data.cpp"
        "ui/screens/common.cpp"
        "ui/screens/splash_screen.cpp"
        "ui/screens/home_screen.cpp"
        "ui/screens/running_screen.cpp"
        "ui/screens/schedule_screen.cpp"
        "ui/screens/achievement_screen.cpp"
        "ui/screens/timer_screen.cpp"
        "ui/screens/alarm_screen.cpp"
        "ui/screens/system_screen.cpp"
        "ui/screens/activity_screen.cpp"
        "ui/screens/complete_confirm_screen.cpp"
        "ui/screens/focus_recovery_screen.cpp"
        "ui/screens/completion_feedback_screen.cpp"
        "ui/screens/voice_screen.cpp"
        "ui/screens/ambient_screen.cpp"
        "network/http_request_gate.cpp"
)

set(SPARK_PRIVATE_REQUIREMENTS
        bt
        esp_adc
        esp_driver_gpio
        esp_driver_i2s
        esp_driver_ledc
        esp_driver_spi
        esp_event
        esp_http_client
        esp_lcd
        esp_netif
        esp_psram
        esp-tls
        esp_wifi
        esp_hw_support
        esp_system
        esp_timer
        heap
        json
        log
        nvs_flash
)

if(SPARK_FIRMWARE_MODE STREQUAL "LOCAL_INTERACTIVE")
    list(APPEND SPARK_MAIN_SRCS
        "app/voice_recorder.cpp"
        "app/voice_playback.cpp"
        "app/timer_alarm.cpp"
        "audio/audio_input.cpp"
        "audio/audio_output.cpp"
        "connectivity/terminal_connectivity.cpp"
        "connectivity/terminal_ble.cpp"
        "network/device_api_provider.cpp"
        "network/device_http_transport.cpp"
        "network/device_voice_client.cpp"
        "ui/screens/ble_provisioning_screen.cpp")
elseif(SPARK_FIRMWARE_MODE STREQUAL "DEVICE_API")
    list(APPEND SPARK_MAIN_SRCS
        "app/voice_recorder.cpp"
        "app/voice_playback.cpp"
        "app/timer_alarm.cpp"
        "audio/audio_input.cpp"
        "audio/audio_output.cpp"
        "network/device_api_provider.cpp"
        "network/device_http_transport.cpp"
        "network/device_voice_client.cpp"
        "connectivity/terminal_connectivity.cpp"
        "connectivity/terminal_ble.cpp"
        "ui/screens/ble_provisioning_screen.cpp")
elseif(SPARK_FIRMWARE_MODE STREQUAL "AUDIO_LOOPBACK_DIAG")
    list(APPEND SPARK_MAIN_SRCS
        "audio/audio_input.cpp"
        "audio/audio_output.cpp"
        "diagnostics/audio_loopback_diag.cpp")
elseif(SPARK_FIRMWARE_MODE STREQUAL "AUDIO_DIAG")
    list(APPEND SPARK_MAIN_SRCS
        "audio/audio_output.cpp"
        "diagnostics/audio_diag.cpp")
elseif(SPARK_FIRMWARE_MODE STREQUAL "MIC_DIAG")
    list(APPEND SPARK_MAIN_SRCS
        "audio/audio_input.cpp"
        "diagnostics/mic_diag.cpp")
endif()

idf_component_register(
    SRCS ${SPARK_MAIN_SRCS}
    INCLUDE_DIRS "." "../config"
    REQUIRES ${SPARK_PRIVATE_REQUIREMENTS}
)

target_compile_definitions(
    ${COMPONENT_LIB}
    PRIVATE SPARK_BUILD_EPOCH_UTC=${SPARK_BUILD_EPOCH_UTC}LL
)

if(SPARK_FIRMWARE_MODE STREQUAL "LOCAL_INTERACTIVE" OR
   SPARK_FIRMWARE_MODE STREQUAL "DEVICE_API")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE SPARK_VOICE_ENABLED=1)
else()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE SPARK_VOICE_ENABLED=0)
endif()

if(SPARK_FIRMWARE_MODE STREQUAL "AUDIO_LOOPBACK_DIAG")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE SPARK_AUDIO_LOOPBACK_DIAG=1 SPARK_MIC_DIAG=0 SPARK_AUDIO_DIAG=0 SPARK_EC11_DIAG=0 SPARK_BUTTON_DIAG=0 SPARK_LOCAL_INTERACTIVE=0 SPARK_DEVICE_API=0 SPARK_BLE_PROVISIONING=0 SPARK_WIFI_PROVISIONING_ONLY=0)
elseif(SPARK_FIRMWARE_MODE STREQUAL "AUDIO_DIAG")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE SPARK_AUDIO_LOOPBACK_DIAG=0 SPARK_MIC_DIAG=0 SPARK_AUDIO_DIAG=1 SPARK_EC11_DIAG=0 SPARK_BUTTON_DIAG=0 SPARK_LOCAL_INTERACTIVE=0 SPARK_DEVICE_API=0 SPARK_BLE_PROVISIONING=0 SPARK_WIFI_PROVISIONING_ONLY=0)
elseif(SPARK_FIRMWARE_MODE STREQUAL "MIC_DIAG")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE SPARK_AUDIO_LOOPBACK_DIAG=0 SPARK_MIC_DIAG=1 SPARK_AUDIO_DIAG=0 SPARK_EC11_DIAG=0 SPARK_BUTTON_DIAG=0 SPARK_LOCAL_INTERACTIVE=0 SPARK_DEVICE_API=0 SPARK_BLE_PROVISIONING=0 SPARK_WIFI_PROVISIONING_ONLY=0)
elseif(SPARK_FIRMWARE_MODE STREQUAL "EC11_DIAG")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE SPARK_AUDIO_LOOPBACK_DIAG=0 SPARK_MIC_DIAG=0 SPARK_AUDIO_DIAG=0 SPARK_EC11_DIAG=1 SPARK_BUTTON_DIAG=0 SPARK_LOCAL_INTERACTIVE=0 SPARK_DEVICE_API=0 SPARK_BLE_PROVISIONING=0 SPARK_WIFI_PROVISIONING_ONLY=0)
elseif(SPARK_FIRMWARE_MODE STREQUAL "BUTTON_DIAG")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE SPARK_AUDIO_LOOPBACK_DIAG=0 SPARK_MIC_DIAG=0 SPARK_AUDIO_DIAG=0 SPARK_EC11_DIAG=0 SPARK_BUTTON_DIAG=1 SPARK_LOCAL_INTERACTIVE=0 SPARK_DEVICE_API=0 SPARK_BLE_PROVISIONING=0 SPARK_WIFI_PROVISIONING_ONLY=0)
elseif(SPARK_FIRMWARE_MODE STREQUAL "LOCAL_INTERACTIVE")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE SPARK_AUDIO_LOOPBACK_DIAG=0 SPARK_MIC_DIAG=0 SPARK_AUDIO_DIAG=0 SPARK_EC11_DIAG=0 SPARK_BUTTON_DIAG=0 SPARK_LOCAL_INTERACTIVE=1 SPARK_DEVICE_API=0 SPARK_BLE_PROVISIONING=1 SPARK_WIFI_PROVISIONING_ONLY=1)
elseif(SPARK_FIRMWARE_MODE STREQUAL "DEVICE_API")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE SPARK_AUDIO_LOOPBACK_DIAG=0 SPARK_MIC_DIAG=0 SPARK_AUDIO_DIAG=0 SPARK_EC11_DIAG=0 SPARK_BUTTON_DIAG=0 SPARK_LOCAL_INTERACTIVE=0 SPARK_DEVICE_API=1 SPARK_BLE_PROVISIONING=1 SPARK_WIFI_PROVISIONING_ONLY=0)
elseif(SPARK_FIRMWARE_MODE STREQUAL "UI_DEMO")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE SPARK_AUDIO_LOOPBACK_DIAG=0 SPARK_MIC_DIAG=0 SPARK_AUDIO_DIAG=0 SPARK_EC11_DIAG=0 SPARK_BUTTON_DIAG=0 SPARK_LOCAL_INTERACTIVE=0 SPARK_DEVICE_API=0 SPARK_BLE_PROVISIONING=0 SPARK_WIFI_PROVISIONING_ONLY=0)
else()
    message(FATAL_ERROR "Unknown SPARK_FIRMWARE_MODE=${SPARK_FIRMWARE_MODE}")
endif()
