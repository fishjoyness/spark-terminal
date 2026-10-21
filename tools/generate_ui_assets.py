"""Generate the small, fixed Spark UI font subset and RGB565 logo asset.

The source font is Microsoft YaHei (a Heiti-style sans serif) and the source
logo is the locked docs/assets/spark-logo-screen.png. Generated files are
firmware inputs; rerun this script only when the locked UI copy changes.
"""

from __future__ import annotations

from pathlib import Path

from PIL import Image, ImageDraw, ImageFont


ROOT = Path(__file__).resolve().parents[1]
OUTPUT_DIR = ROOT / "main" / "ui" / "assets"
REGULAR_FONT = Path(r"C:\Windows\Fonts\msyh.ttc")
BOLD_FONT = Path(r"C:\Windows\Fonts\msyhbd.ttc")
LOGO_SOURCE = ROOT / "docs" / "assets" / "spark-logo-screen.png"
PRINTABLE_ASCII = "".join(chr(codepoint) for codepoint in range(0x20, 0x7F))


# Each tuple is (pixel size, bold, all strings rendered with that style).
# Keeping exact style-specific subsets avoids embedding a full Unicode font.
FONT_STYLES = [
    (12, False, "0123456789-/ ?"),
    # BLE provisioning screen: keep these in sync with draw_ble_provisioning.
    (13, False, "RED  EXIT"),
    (15, False, "OPEN SPARK APP"),
    (17, False, "Spark-abcdefABCDEF0123456789"),
    (24, True, "SETUP DEVICE"),
    (30, True, "0123456789"),
    (14, False, "完成次数连续专注固定测试模式不会连接真实千问固件网络数据同步在线离线正常异常已连接未连接LOCAL_ONLYLOCAL FIXTURERETURNING HOME0123456789 条" + PRINTABLE_ASCII),
    (16, False, "08/13　周日周一周二周三周四周五周六08月13日15秒内说完请稍候网络语音暂不可用已返回本地模式NETWORKSERVERSESSIONFIXTURE OFFAUTHMIC0123456789:- "),
    (18, False, "准备开始请稍候14:00 - 16:00写数学当前只支持本地命令AI 暂无不可用回答内容准备中语音测试已收到。数学刷题408数据结构VOICE RECEIVED今天已专注 2 小时 06 分，完成 4 次。0123456789闹钟暂无闹钟暂无已开启闹钟按旋钮查看新建全部共个今天明天周一周二周三周四周五周六周日已开启开关仅一次每天每周工作日绿键红键返回保存取消旋转设置小时分钟继续选择重复方式时间重复状态开启关闭删除闹钟按下选择确认删除按任意键停止" + PRINTABLE_ASCII),
    (19, False, "0123456789:"),
    (20, False, "14:00 - 16:0016:00 - 18:00写数学英语阅读数学·听课数学·刷题数学·错题复盘英语·背单词英语·刷题英语·听课英语·听力408·听课408·复盘项目·学校项目·自己研究政治·背诵政治·刷题政治·听课政治·复盘今天后面暂无安排0123456789: 次天?…-"),
    (21, False, "16:0018:00英语阅读错题复盘日程待同步今天后面暂无安排0123456789:?…-"),
    (22, False, "数学·听课数学·刷题数学·错题复盘英语·背单词英语·刷题英语·听课英语·听力408·听课408·刷题408·复盘项目·学校项目·自己研究政治·背诵政治·刷题政治·听课政治·复盘今日日程今日成就数学听课刷题错题复盘"),
    (23, False, "数学英语408项目政治听课刷题错题复盘背单词听力学校自己研究背诵"),
    (24, False, "完成本次专注？聆听中正在处理正在发送正在回答"),
    (25, False, "VOICE ERROR"),
    (27, False, "14:00 - 16:00写数学专注完成计划待同步本时段暂无计划?…-"),
    (28, False, "00:31:18Welcome to Spark"),
    (31, True, "数学·听课数学·刷题数学·错题复盘英语·背单词英语·刷题英语·听课英语·听力408·听课408·刷题408·复盘项目·学校项目·自己研究政治·背诵政治·刷题政治·听课政治·复盘"),
    (37, True, "0123456789% 小时分统计待同步"),
    (38, False, "0123456789:"),
    (65, False, "0123456789:"),
    (22, True, "选择科目今日日程今日成就快速计时设置闹钟响了数学系统状态音量Spark AI正在听你说正在回答闹钟列表新建闹钟编辑闹钟确认删除"),
    (27, True, "专注完成"),
    (28, True, "Welcome to SparkGoodbye Spark"),
]


def pack_alpha(image: Image.Image) -> bytes:
    values = [pixel // 17 for pixel in image.getdata()]
    packed = bytearray()
    for index in range(0, len(values), 2):
        high = values[index] & 0x0F
        low = values[index + 1] & 0x0F if index + 1 < len(values) else 0
        packed.append((high << 4) | low)
    return bytes(packed)


def generate_font() -> None:
    bitmap = bytearray()
    glyphs: list[tuple[int, int, int, int, int, int, int, int, int]] = []

    for size, bold, strings in FONT_STYLES:
        font_path = BOLD_FONT if bold else REGULAR_FONT
        font = ImageFont.truetype(str(font_path), size=size)
        for character in sorted(set("".join(strings))):
            codepoint = ord(character)
            left, top, right, bottom = font.getbbox(character, anchor="ls")
            width = max(0, right - left)
            height = max(0, bottom - top)
            advance = max(1, round(font.getlength(character)))
            offset = len(bitmap)

            if width > 0 and height > 0:
                glyph_image = Image.new("L", (width, height), 0)
                draw = ImageDraw.Draw(glyph_image)
                draw.text((-left, -top), character, font=font, fill=255, anchor="ls")
                bitmap.extend(pack_alpha(glyph_image))

            glyphs.append(
                (
                    codepoint,
                    offset,
                    size,
                    1 if bold else 0,
                    width,
                    height,
                    left,
                    top,
                    advance,
                )
            )

    header = """#pragma once

#include <cstddef>
#include <cstdint>

#include "ui/font.h"

namespace spark::ui::assets {

extern const uint8_t kFontBitmap[];
extern const std::size_t kFontBitmapSize;
extern const FontGlyph kFontGlyphs[];
extern const std::size_t kFontGlyphCount;

}  // namespace spark::ui::assets
"""

    source_lines = [
        '#include "ui/assets/ui_font_data.h"',
        "",
        "namespace spark::ui::assets {",
        "",
        "const uint8_t kFontBitmap[] = {",
    ]
    for start in range(0, len(bitmap), 20):
        source_lines.append(
            "    " + ", ".join(f"0x{value:02X}" for value in bitmap[start : start + 20]) + ","
        )
    source_lines.extend(
        [
            "};",
            "",
            "const std::size_t kFontBitmapSize = sizeof(kFontBitmap);",
            "",
            "const FontGlyph kFontGlyphs[] = {",
        ]
    )
    for codepoint, offset, size, bold, width, height, x_off, y_off, advance in glyphs:
        source_lines.append(
            "    {"
            f"0x{codepoint:04X}, {offset}, {size}, {bold}, {width}, {height}, "
            f"{x_off}, {y_off}, {advance}"
            "},"
        )
    source_lines.extend(
        [
            "};",
            "",
            "const std::size_t kFontGlyphCount = sizeof(kFontGlyphs) / sizeof(kFontGlyphs[0]);",
            "",
            "}  // namespace spark::ui::assets",
            "",
        ]
    )

    (OUTPUT_DIR / "ui_font_data.h").write_text(header, encoding="utf-8")
    (OUTPUT_DIR / "ui_font_data.cpp").write_text("\n".join(source_lines), encoding="utf-8")
    print(f"font glyphs={len(glyphs)} alpha_bytes={len(bitmap)}")


def generate_logo() -> None:
    image = Image.open(LOGO_SOURCE).convert("RGB")
    width, height = image.size
    rgb565 = bytearray()
    for red, green, blue in image.getdata():
        value = ((red & 0xF8) << 8) | ((green & 0xFC) << 3) | (blue >> 3)
        rgb565.extend(((value >> 8) & 0xFF, value & 0xFF))

    header = f"""#pragma once

#include <cstddef>
#include <cstdint>

namespace spark::ui::assets {{

inline constexpr int kSparkLogoWidth = {width};
inline constexpr int kSparkLogoHeight = {height};
extern const uint8_t kSparkLogoRgb565[];
extern const std::size_t kSparkLogoRgb565Size;

}}  // namespace spark::ui::assets
"""
    source_lines = [
        '#include "ui/assets/spark_logo_data.h"',
        "",
        "namespace spark::ui::assets {",
        "",
        "const uint8_t kSparkLogoRgb565[] = {",
    ]
    for start in range(0, len(rgb565), 20):
        source_lines.append(
            "    " + ", ".join(f"0x{value:02X}" for value in rgb565[start : start + 20]) + ","
        )
    source_lines.extend(
        [
            "};",
            "",
            "const std::size_t kSparkLogoRgb565Size = sizeof(kSparkLogoRgb565);",
            "",
            "}  // namespace spark::ui::assets",
            "",
        ]
    )
    (OUTPUT_DIR / "spark_logo_data.h").write_text(header, encoding="utf-8")
    (OUTPUT_DIR / "spark_logo_data.cpp").write_text("\n".join(source_lines), encoding="utf-8")
    print(f"logo={width}x{height} rgb565_bytes={len(rgb565)}")


def main() -> None:
    OUTPUT_DIR.mkdir(parents=True, exist_ok=True)
    generate_font()
    generate_logo()


if __name__ == "__main__":
    main()
