"""比對獨立 Mac、Linux 測試紀錄中的原始附件和實際 WebView 回傳畫格。"""
import re
import sys
from pathlib import Path

from PIL import Image, ImageStat


def png(text, platform):
    result, = re.findall(rf"^{platform} PNG ([0-9]+) ([0-9a-f]{{64}})\b", text, re.M)
    return result


def preview(text, frame):
    coordinates, = re.findall(r"^WebView (\d+) (\d+)", text, re.M)
    x, y = map(int, coordinates)
    with Image.open(frame) as image:
        if image.format != "JPEG" or image.size != (960, 600) or x+128 > 960 or y+128 > 600:
            raise ValueError("畫格尺寸或縮圖位置錯誤")
        image = image.convert("RGB")
        values = []
        for j in range(4):
            for i in range(4):
                left, top = x + 8 + i*28, y + 8 + j*28
                tile = image.crop((left, top, left+28, top+28))
                values.extend(map(int, ImageStat.Stat(tile).mean))
        return values


if __name__ == "__main__":
    host = Path(sys.argv[2]).read_text()
    source = png(Path(sys.argv[1]).read_text(), "Mac")
    if source != png(host, "Linux"):
        raise SystemExit("兩端原圖不符")
    rgb, = re.findall(r"^Linux RGB \[([0-9 ]+)\]", host, re.M)
    original = list(map(int, rgb.split()))
    if len(original) != 48 or not all(0 <= v <= 255 for v in original):
        raise ValueError("預覽分區資料不完整")
    received = preview(host, sys.argv[3])
    errors = [abs(a - b) for a, b in zip(received, original)]
    if max(errors) > 8 or sum(errors) > 3 * len(errors):
        raise SystemExit(f"回傳預覽色差過大，最大 {max(errors)}")
    print(f"原圖 {source[0]} 位元組一致，回傳預覽分區色差平均 {sum(errors)/48:.2f}，最大 {max(errors)}")
