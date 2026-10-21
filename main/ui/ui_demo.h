#pragma once

#include "ui/ui.h"
#include "ui/ui_types.h"

namespace spark::ui {

class UiDemo {
public:
    explicit UiDemo(Ui& ui);
    void run();

private:
    bool present(const char* step_name, uint32_t hold_ms);
    bool present_frame(uint32_t frame_ms);
    bool animate_completion();
    bool animate_voice_processing();
    bool animate_voice_answer();

    Ui& ui_;
    DemoModel model_;
};

}  // namespace spark::ui
