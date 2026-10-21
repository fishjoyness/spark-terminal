#pragma once

#include "ui/ui_types.h"

namespace spark::ui {

inline DemoModel make_demo_model()
{
    return {
        {"08/13　周四", "14:23"},
        {"08/13　周四", "14:54"},
        {"14:00 - 16:00", "写数学"},
        {"16:00 - 18:00", "英语阅读"},
        {{"14:00 - 16:00", "写数学"}, "数学·刷题", "00:31:18", SubjectColor::kMath},
        {{"16:00", "英语阅读"}, {"18:00", "错题复盘"}},
        "1-2 / 4",
        {"2 小时 06 分", "4 次", "7 天"},
    };
}

}  // namespace spark::ui
