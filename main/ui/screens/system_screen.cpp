#include "ui/screens/screens.h"

#include <algorithm>
#include <cstdio>

#include "audio/voice_volume.h"
#include "ui/screens/common.h"
#include "ui/text_viewport.h"
#include "ui/ui_theme.h"

namespace spark::ui::screens {

void draw_system_settings(
    Canvas& canvas,
    const HeaderModel& header,
    std::size_t selected_index)
{
    draw_page_base(canvas, header);
    canvas.draw_text(20, 70, "系统设置", 22, colors::kPrimaryText, FontWeight::kBold);
    constexpr const char* kItems[]{"音量", "屏幕亮度", "Wi-Fi", "设备信息"};
    for (std::size_t index = 0U; index < 4U; ++index) {
        const int top = 79 + static_cast<int>(index) * 35;
        const bool selected = index == selected_index;
        if (selected) {
            canvas.fill_rounded_rect({20, top, 280, 32}, 5, colors::kSurface);
            canvas.fill_rounded_rect({20, top, 4, 32}, 2, colors::kSelection);
        }
        canvas.draw_text(
            34, top + 23, kItems[index], 18,
            selected ? colors::kPrimaryText : colors::kSecondaryText,
            selected ? FontWeight::kBold : FontWeight::kRegular);
    }
    canvas.draw_text_center(160, 224, "红键返回", 18, colors::kSecondaryText);
}

void draw_volume_setting(
    Canvas& canvas,
    const HeaderModel& header,
    std::uint8_t volume_percent)
{
    draw_page_base(canvas, header);
    canvas.draw_text(20, 70, "音量", 22, colors::kPrimaryText, FontWeight::kBold);

    char value[12]{};
    std::snprintf(value, sizeof(value), "%u%%", volume_percent);
    const bool test_range = audio::voice_volume_is_test_range(volume_percent);
    canvas.draw_text_center(
        160, 113, value, 37,
        test_range ? colors::kWarning : colors::kPrimaryText,
        FontWeight::kBold);

    constexpr int kBarX = 32;
    constexpr int kBarY = 128;
    constexpr int kBarWidth = 256;
    constexpr int kBarHeight = 10;
    constexpr int kSafeWidth =
        kBarWidth * audio::kRecommendedSafeVoiceVolumePercent /
        audio::kMaximumVoiceVolumePercent;
    canvas.fill_rounded_rect({kBarX, kBarY, kBarWidth, kBarHeight}, 5, colors::kSurface);
    const int normal_percent = std::min<int>(
        volume_percent, audio::kRecommendedSafeVoiceVolumePercent);
    const int normal_width =
        kBarWidth * normal_percent / audio::kMaximumVoiceVolumePercent;
    if (normal_width > 0) {
        canvas.fill_rounded_rect(
            {kBarX, kBarY, normal_width, kBarHeight}, 5, colors::kSelection);
    }
    if (test_range) {
        const int total_width =
            kBarWidth * volume_percent / audio::kMaximumVoiceVolumePercent;
        canvas.fill_rect(
            {kBarX + kSafeWidth, kBarY,
             std::max(0, total_width - kSafeWidth), kBarHeight},
            colors::kWarning);
    }
    canvas.fill_rect({kBarX + kSafeWidth, kBarY - 3, 1, kBarHeight + 6}, colors::kWarning);

    if (test_range) {
        canvas.draw_text_center(160, 169, "高音量测试", 18, colors::kWarning);
        canvas.draw_text_center(160, 194, "可能出现发闷或失真", 18, colors::kSecondaryText);
    } else if (volume_percent == audio::kRecommendedSafeVoiceVolumePercent) {
        canvas.draw_text_center(160, 179, "推荐音量上限", 18, colors::kSelection);
    } else {
        canvas.draw_text_center(160, 179, "旋转调节", 18, colors::kSecondaryText);
    }
    canvas.draw_text_center(160, 224, "按下保存 · 红键取消", 18, colors::kSecondaryText);
}

void draw_brightness_setting(
    Canvas& canvas,
    const HeaderModel& header,
    std::uint8_t brightness_percent)
{
    draw_page_base(canvas, header);
    canvas.draw_text(20, 70, "屏幕亮度", 22, colors::kPrimaryText, FontWeight::kBold);
    char value[12]{};
    std::snprintf(value, sizeof(value), "%u%%", brightness_percent);
    canvas.draw_text_center(
        160, 120, value, 38, colors::kPrimaryText, FontWeight::kBold);
    canvas.fill_rounded_rect({32, 138, 256, 10}, 5, colors::kSurface);
    const int width = 256 * brightness_percent / 100;
    canvas.fill_rounded_rect({32, 138, width, 10}, 5, colors::kSelection);
    canvas.draw_text_center(160, 181, "旋转调节", 18, colors::kSecondaryText);
    canvas.draw_text_center(160, 224, "按下保存 · 红键取消", 18, colors::kSecondaryText);
}

void draw_wifi_settings(
    Canvas& canvas,
    const HeaderModel& header,
    const WifiSettingsItem* items,
    std::size_t item_count,
    std::size_t selected_index,
    const char* status_text)
{
    draw_page_base(canvas, header);
    canvas.draw_text(20, 68, "Wi-Fi", 22, colors::kPrimaryText, FontWeight::kBold);
    if (status_text != nullptr && status_text[0] != '\0') {
        canvas.draw_text_right(300, 68, status_text, 14, colors::kSecondaryText);
    }
    constexpr std::size_t kVisible = 4U;
    std::size_t first = selected_index >= kVisible ? selected_index - kVisible + 1U : 0U;
    if (item_count > kVisible && first + kVisible > item_count) first = item_count - kVisible;
    for (std::size_t row = 0U; row < kVisible && first + row < item_count; ++row) {
        const std::size_t index = first + row;
        const int top = 78 + static_cast<int>(row) * 34;
        const bool selected = index == selected_index;
        if (selected) {
            canvas.fill_rounded_rect({20, top, 280, 31}, 5, colors::kSurface);
            canvas.fill_rounded_rect({20, top, 4, 31}, 2, colors::kSelection);
        }
        const char* ssid = items[index].ssid != nullptr ? items[index].ssid : "";
        canvas.draw_text(34, top + 22, ssid, 17,
                         selected ? colors::kPrimaryText : colors::kSecondaryText);
        const char* badge = items[index].connected
            ? "已连接"
            : (items[index].saved ? "已保存" : "App 配网");
        canvas.draw_text_right(
            290, top + 22, badge, 13,
            items[index].connected ? colors::kPositive : colors::kSecondaryText);
    }
    canvas.draw_text_center(160, 224, "旋转选择 · 红键返回", 16, colors::kSecondaryText);
}

void draw_device_info(
    Canvas& canvas,
    const HeaderModel& header,
    const DeviceInfoModel& info)
{
    draw_page_base(canvas, header);
    canvas.draw_text(20, 67, "Spark Terminal V1", 21, colors::kPrimaryText, FontWeight::kBold);
    const char* labels[]{"固件", "Wi-Fi", "网络", "Backend", "IP", "数据同步"};
    const char* values[]{info.firmware, info.ssid, info.network, info.backend, info.ip, info.sync};
    for (std::size_t index = 0U; index < 6U; ++index) {
        const int baseline = 91 + static_cast<int>(index) * 22;
        const char* value =
            values[index] != nullptr && values[index][0] != '\0' ? values[index] : "--";
        TextLayoutCursor value_cursor = begin_text_layout(
            value, count_utf8_codepoints(value), kDeviceInfoValueColumnWidth,
            kDeviceInfoTextSize);
        TextVisualLine value_line{};
        canvas.draw_text(
            kDeviceInfoLabelX, baseline, labels[index],
            kDeviceInfoTextSize, colors::kSecondaryText);
        if (next_visual_line(&value_cursor, &value_line)) {
            canvas.draw_text_range(
                kDeviceInfoValueX, baseline, value_line.text,
                value_line.byte_length, kDeviceInfoTextSize,
                colors::kPrimaryText);
        }
    }
    canvas.draw_text_center(160, 232, "红键返回", 15, colors::kSecondaryText);
}

}  // namespace spark::ui::screens
