#include "diagnostics/ec11_diag.h"

#include "input/ec11.h"
#include "pins.h"

#include "esp_err.h"
#include "esp_log.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace spark::diagnostics {
namespace {

constexpr char kTag[] = "spark_ec11_diag";

// 当前 FreeRTOS:
//
// CONFIG_FREERTOS_HZ = 100
//
// 所以：
// 1 tick = 10 ms
//
// 原来的 1 ms：
// pdMS_TO_TICKS(1) == 0
//
// 会导致循环几乎不阻塞，CPU0 Idle Task 得不到运行，
// 最终触发 Task Watchdog。
//
// 诊断阶段先使用 10 ms。
constexpr int kPollIntervalMs = 10;

}  // namespace


[[noreturn]] void run_ec11_diag()
{
    spark::input::Ec11 encoder(
        spark::pins::kEc11A,
        spark::pins::kEc11B,
        spark::pins::kEc11Button
    );

    ESP_ERROR_CHECK(
        encoder.init()
    );


    ESP_LOGI(
        kTag,
        "Spark terminal EC11_DIAG"
    );

    ESP_LOGI(
        kTag,
        "EC11_DIAG ready: A=GPIO%d B=GPIO%d CLICK=GPIO%d",
        static_cast<int>(spark::pins::kEc11A),
        static_cast<int>(spark::pins::kEc11B),
        static_cast<int>(spark::pins::kEc11Button)
    );

    ESP_LOGI(
        kTag,
        "BENCH TESTED; expected: CW / CCW / CLICK"
    );


    while (true) {

        const spark::input::Ec11Events events =
            encoder.poll();


        if (events.detents > 0) {

            ESP_LOGI(
                kTag,
                "CW"
            );
        }

        else if (events.detents < 0) {

            ESP_LOGI(
                kTag,
                "CCW"
            );
        }


        if (events.click) {

            ESP_LOGI(
                kTag,
                "CLICK"
            );
        }


        // 关键：
        // 10 ms = 1 个 FreeRTOS tick
        // 确保 CPU0 Idle Task 有机会运行。
        vTaskDelay(
            pdMS_TO_TICKS(
                kPollIntervalMs
            )
        );
    }
}

}  // namespace spark::diagnostics
