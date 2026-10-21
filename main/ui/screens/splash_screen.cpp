#include "ui/screens/screens.h"

#include "ui/assets/spark_logo_data.h"
#include "ui/ui_theme.h"

namespace spark::ui::screens {

void draw_splash(Canvas& canvas)
{
    canvas.clear(colors::kBlack);
    canvas.draw_rgb565_image(
        (kScreenWidth - assets::kSparkLogoWidth) / 2,
        15,
        assets::kSparkLogoWidth,
        assets::kSparkLogoHeight,
        assets::kSparkLogoRgb565);
    canvas.draw_text_center(
        kScreenWidth / 2,
        198,
        "Welcome to Spark",
        28,
        colors::kPrimaryText,
        FontWeight::kBold);
}

void draw_goodbye(Canvas& canvas)
{
    canvas.clear(colors::kBlack);
    canvas.draw_rgb565_image(
        (kScreenWidth - assets::kSparkLogoWidth) / 2,
        15,
        assets::kSparkLogoWidth,
        assets::kSparkLogoHeight,
        assets::kSparkLogoRgb565);
    canvas.draw_text_center(
        kGoodbyeTextCenterX,
        kGoodbyeTextBaselineY,
        kGoodbyeText,
        kGoodbyeTextSize,
        colors::kPrimaryText,
        kGoodbyeTextWeight);
}

void draw_sleep_blocked(Canvas& canvas, const char* detail)
{
    canvas.clear(colors::kBackground);
    canvas.draw_text_center(
        kScreenWidth / 2, 78, "暂不休眠", 24,
        colors::kPrimaryText, FontWeight::kBold);
    canvas.draw_text_center(
        kScreenWidth / 2, 132,
        detail != nullptr ? detail : "当前状态不允许休眠",
        16, colors::kSecondaryText);
    canvas.draw_text_center(
        kScreenWidth / 2, 207, "RED  返回", 13,
        colors::kSelection);
}

}  // namespace spark::ui::screens
