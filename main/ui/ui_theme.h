#pragma once

#include <cstdint>

namespace spark::ui {

inline constexpr int kScreenWidth = 320;
inline constexpr int kScreenHeight = 240;
inline constexpr int kHeaderHeight = 40;
inline constexpr int kContentTop = 41;
inline constexpr int kSideMargin = 16;

struct Rect {
    int x;
    int y;
    int width;
    int height;
};

constexpr uint16_t rgb565(uint8_t red, uint8_t green, uint8_t blue)
{
    return static_cast<uint16_t>(
        ((red & 0xF8U) << 8U) |
        ((green & 0xFCU) << 3U) |
        (blue >> 3U));
}

namespace colors {

inline constexpr uint16_t kBackground = rgb565(0x0B, 0x0F, 0x14);
inline constexpr uint16_t kAmbientBackground = rgb565(0x08, 0x0B, 0x0F);
inline constexpr uint16_t kBlack = rgb565(0x00, 0x00, 0x00);
inline constexpr uint16_t kSurface = rgb565(0x12, 0x19, 0x22);
inline constexpr uint16_t kPrimaryText = rgb565(0xF2, 0xF5, 0xF7);
inline constexpr uint16_t kSecondaryText = rgb565(0x8B, 0x94, 0x9E);
inline constexpr uint16_t kAmbientText = rgb565(0xBB, 0xC2, 0xC9);
inline constexpr uint16_t kAmbientSecondary = rgb565(0x66, 0x70, 0x7A);
inline constexpr uint16_t kDivider = rgb565(0x27, 0x31, 0x3D);
inline constexpr uint16_t kAmbientDivider = rgb565(0x1D, 0x25, 0x2E);
inline constexpr uint16_t kSelection = rgb565(0x4C, 0xA7, 0xFF);
inline constexpr uint16_t kPositive = rgb565(0x2B, 0xCB, 0x70);
inline constexpr uint16_t kWarning = rgb565(0xF5, 0xB9, 0x42);
inline constexpr uint16_t kDanger = rgb565(0xFF, 0x5A, 0x5F);

inline constexpr uint16_t kMath = rgb565(0x4C, 0x9A, 0xFF);
inline constexpr uint16_t kEnglish = rgb565(0x22, 0xB8, 0xA7);
inline constexpr uint16_t kCs408 = rgb565(0x9B, 0x7B, 0xFF);
inline constexpr uint16_t kProject = rgb565(0xF5, 0x9E, 0x42);
inline constexpr uint16_t kPolitics = rgb565(0xE6, 0x5C, 0x8A);

}  // namespace colors

}  // namespace spark::ui
