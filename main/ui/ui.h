#pragma once

#include <cstddef>
#include <cstdint>

#include "lcd/lcd_display.h"
#include "ui/canvas.h"

namespace spark::ui {

class Ui {
public:
    explicit Ui(spark::lcd::LcdDisplay& display);
    ~Ui();

    Ui(const Ui&) = delete;
    Ui& operator=(const Ui&) = delete;

    bool init();
    Canvas& canvas();
    bool present();
    bool present(Rect region);
    bool set_brightness_percent(std::uint8_t percent);
    bool enter_sleep();

private:
    spark::lcd::LcdDisplay& display_;
    uint8_t* page_buffer_ = nullptr;
    Canvas* canvas_ = nullptr;
};

}  // namespace spark::ui
