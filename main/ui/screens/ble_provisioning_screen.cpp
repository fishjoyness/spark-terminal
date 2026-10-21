#include "ui/screens/screens.h"

#include "ui/ui_theme.h"

namespace spark::ui::screens {

void draw_ble_provisioning(Canvas& canvas, const char* device_name,
                           const char* verification_code)
{
    canvas.clear(colors::kBackground);
    canvas.fill_circle(160, 38, 18, colors::kDivider);
    canvas.stroke_circle(160, 38, 9, 2, colors::kSelection);
    canvas.draw_text_center(160, 82, "SETUP DEVICE", 24, colors::kPrimaryText,
                            FontWeight::kBold);
    canvas.draw_text_center(160, 111, device_name, 17, colors::kSecondaryText);
    canvas.fill_rounded_rect({82, 126, 156, 53}, 12, colors::kSurface);
    canvas.draw_text_center(160, 163, verification_code, 30, colors::kPrimaryText,
                            FontWeight::kBold);
    canvas.draw_text_center(160, 205, "OPEN SPARK APP", 15,
                            colors::kSelection);
    canvas.draw_text_center(160, 229, "RED  EXIT", 13,
                            colors::kSecondaryText);
}

void draw_wifi_unavailable(Canvas& canvas)
{
    canvas.clear(colors::kBackground);
    canvas.fill_circle(160, 47, 20, colors::kDivider);
    canvas.stroke_circle(160, 47, 10, 2, colors::kSelection);
    canvas.draw_text_center(160, 94, "NO WIFI", 26, colors::kPrimaryText,
                            FontWeight::kBold);
    canvas.draw_text_center(160, 145, "HOLD GREEN", 18, colors::kSelection,
                            FontWeight::kBold);
    canvas.draw_text_center(160, 174, "TO SETUP", 18, colors::kSelection,
                            FontWeight::kBold);
    canvas.draw_text_center(160, 222, "GREEN SHORT  VOICE", 12,
                            colors::kSecondaryText);
}

void draw_device_not_paired(Canvas& canvas)
{
    canvas.clear(colors::kBackground);
    canvas.fill_circle(160, 47, 20, colors::kDivider);
    canvas.stroke_circle(160, 47, 10, 2, colors::kSelection);
    canvas.draw_text_center(160, 92, "DEVICE NOT PAIRED", 20,
                            colors::kPrimaryText, FontWeight::kBold);
    canvas.draw_text_center(160, 145, "HOLD GREEN", 18, colors::kSelection,
                            FontWeight::kBold);
    canvas.draw_text_center(160, 174, "TO SETUP", 18, colors::kSelection,
                            FontWeight::kBold);
    canvas.draw_text_center(160, 222, "OPEN SPARK APP", 12,
                            colors::kSecondaryText);
}

}  // namespace spark::ui::screens
