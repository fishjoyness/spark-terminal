"""Generate the bounded 18 px GB2312/common-CJK firmware font asset."""

from pathlib import Path
from PIL import Image, ImageDraw, ImageFont


ROOT = Path(__file__).resolve().parents[1]
FONT_PATH = Path(r"C:\Windows\Fonts\Noto Sans SC (TrueType).otf")
OUTPUT_CPP = ROOT / "main/ui/assets/ui_font_cjk18_data.cpp"
OUTPUT_H = ROOT / "main/ui/assets/ui_font_cjk18_data.h"
PIXEL_SIZE = 18


def gb2312_characters() -> list[str]:
    characters: set[str] = set()
    for lead in range(0xA1, 0xF8):
        for trail in range(0xA1, 0xFF):
            try:
                value = bytes((lead, trail)).decode("gb2312")
            except UnicodeDecodeError:
                continue
            if len(value) == 1 and ord(value) >= 0x80:
                characters.add(value)
    characters.update("□…—·，。！？：；（）《》“”‘’")
    return sorted(characters, key=ord)


def pack_alpha(image: Image.Image) -> bytes:
    pixels = list(image.getdata())
    result = bytearray()
    for index in range(0, len(pixels), 2):
        high = (pixels[index] * 15 + 127) // 255
        low = (pixels[index + 1] * 15 + 127) // 255 if index + 1 < len(pixels) else 0
        result.append((high << 4) | low)
    return bytes(result)


def main() -> None:
    if not FONT_PATH.exists():
        raise SystemExit(f"font not found: {FONT_PATH}")
    font = ImageFont.truetype(str(FONT_PATH), PIXEL_SIZE)
    bitmap = bytearray()
    glyphs: list[tuple[int, int, int, int, int, int, int]] = []
    for character in gb2312_characters():
        box = font.getbbox(character, anchor="ls")
        if box is None:
            continue
        left, top, right, bottom = box
        width = max(0, right - left)
        height = max(0, bottom - top)
        advance = max(1, round(font.getlength(character)))
        offset = len(bitmap)
        if width and height:
            image = Image.new("L", (width, height), 0)
            draw = ImageDraw.Draw(image)
            draw.text((-left, -top), character, fill=255, font=font, anchor="ls")
            bitmap.extend(pack_alpha(image))
        glyphs.append((ord(character), offset, width, height, left, top, advance))

    header = """#pragma once

#include <cstddef>
#include <cstdint>

#include \"ui/font.h\"

namespace spark::ui::assets {

extern const uint8_t kCjk18Bitmap[];
extern const std::size_t kCjk18BitmapSize;
extern const FontGlyph kCjk18Glyphs[];
extern const std::size_t kCjk18GlyphCount;

}  // namespace spark::ui::assets
"""
    OUTPUT_H.write_text(header, encoding="utf-8", newline="\n")

    lines = [
        '#include "ui/assets/ui_font_cjk18_data.h"',
        "",
        "namespace spark::ui::assets {",
        "",
        "// Generated from Noto Sans SC. Coverage: GB2312 plus common CJK punctuation.",
        "const uint8_t kCjk18Bitmap[] = {",
    ]
    for index in range(0, len(bitmap), 20):
        chunk = ", ".join(f"0x{value:02X}" for value in bitmap[index:index + 20])
        lines.append(f"    {chunk},")
    lines.extend([
        "};",
        "const std::size_t kCjk18BitmapSize = sizeof(kCjk18Bitmap);",
        "",
        "const FontGlyph kCjk18Glyphs[] = {",
    ])
    for codepoint, offset, width, height, left, top, advance in glyphs:
        lines.append(
            f"    {{0x{codepoint:04X}, {offset}, {PIXEL_SIZE}, 0, "
            f"{width}, {height}, {left}, {top}, {advance}}},"
        )
    lines.extend([
        "};",
        "const std::size_t kCjk18GlyphCount = sizeof(kCjk18Glyphs) / sizeof(kCjk18Glyphs[0]);",
        "",
        "}  // namespace spark::ui::assets",
        "",
    ])
    OUTPUT_CPP.write_text("\n".join(lines), encoding="utf-8", newline="\n")
    required = "写英语背单词暂无计划今天时间专注完成"
    codepoints = {entry[0] for entry in glyphs}
    missing = [character for character in required if ord(character) not in codepoints]
    if missing:
        raise SystemExit(f"required glyphs missing: {''.join(missing)}")
    print(
        f"generated glyphs={len(glyphs)} bitmapBytes={len(bitmap)} "
        f"source={FONT_PATH.name} requiredCoverage=OK"
    )


if __name__ == "__main__":
    main()
