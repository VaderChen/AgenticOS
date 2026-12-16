"""確認兩個完全重疊的不同色圖案，重排後輸出 PDF 的實際可見色彩。"""
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from office_slide_shapes_smoke import office


def main(binary, root):
    shapes = [dict(id=i, part=2, x=1000000, y=1000000, w=3000000, h=3000000,
                   insert_shape="rect", fill=color) for i, color in [(51, "#FF0000"), (52, "#0000FF")]]
    source = root / "layers.pptx"
    office(binary, "save", "pptx", source, request=dict(append=["測試"], slide_objects=shapes))
    revision = office(binary, "read", source, request=dict(part=2))["revision"]
    for ids, expected in [([51, 52], 2), ([52, 51], 0)]:
        pdf = root / f"layers-{expected}.pdf"
        office(binary, "pdf", source, pdf, request=dict(revision=revision, slide_layers=[dict(part=2, ids=ids)]))
        ppm = subprocess.check_output(["pdftoppm", "-f", "2", "-l", "2", "-singlefile",
                                       "-scale-to", "200", str(pdf)], timeout=20)
        magic, size, maximum, pixels = ppm.split(b"\n", 3)
        assert magic == b"P6" and maximum == b"255"
        width, height = map(int, size.split())
        pos = (height // 3 * width + width // 4) * 3
        rgb = pixels[pos:pos+3]
        assert rgb[expected] > 220 and rgb[2-expected] < 32, rgb
    print("PDF 兩層重疊圖案調換後，取樣藍色及紅色均通過")


if __name__ == "__main__":
    with TemporaryDirectory() as folder:
        main(sys.argv[1], Path(folder))
