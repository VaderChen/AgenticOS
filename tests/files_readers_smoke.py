"""Linux 看圖與 PDF 閱讀器共用的預覽協定測試。"""
import subprocess
import sys
import tempfile
from pathlib import Path


def render(*args):
    result = subprocess.run([sys.argv[1], "--files", "--ui", *args],
                            stdout=subprocess.PIPE, timeout=20, check=True)
    header, pixels = result.stdout.split(b"\n", 1)
    fields = header.decode().split("\t")
    assert len(pixels) == 4 * int(fields[1]) * int(fields[2]), fields
    return fields, pixels


def document():
    data = bytearray(b"%PDF-1.4\n")
    offsets = []
    objects = ["<< /Type /Catalog /Pages 2 0 R >>",
               "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>"]
    for idx in (5, 6):
        objects.append(f"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 100] /Resources << >> /Contents {idx} 0 R >>")
    for color in ("1 0 0", "0 0 1"):
        content = f"{color} rg 0 0 200 100 re f\n"
        objects.append(f"<< /Length {len(content)} >>\nstream\n{content}endstream")
    for idx, item in enumerate(objects, 1):
        offsets.append(len(data))
        data.extend(f"{idx} 0 obj\n{item}\nendobj\n".encode())
    start = len(data)
    data.extend(b"xref\n0 7\n0000000000 65535 f \n")
    for offset in offsets:
        data.extend(f"{offset:010d} 00000 n \n".encode())
    data.extend(f"trailer\n<< /Size 7 /Root 1 0 R >>\nstartxref\n{start}\n%%EOF\n".encode())
    return data


with tempfile.TemporaryDirectory() as tmp:
    svg = Path(tmp, "商標 Logo.SVG")
    svg.write_text('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 20 10">'
                   '<rect width="10" height="10" fill="red"/>'
                   '<image href="file:///etc/passwd" width="20" height="10"/></svg>')
    header, pixels = render("preview", svg, "800x480")
    assert header == ["I", "800", "400", "800", "400"], header
    assert pixels[:4] == bytes.fromhex("0000ff00") and pixels[-4:] == bytes.fromhex("ffffff00")
    strip = subprocess.check_output([sys.argv[1], "--files", "--ui", "thumbnail-strip",
                                     tmp, "48", svg.name], timeout=10)
    assert strip[:2] == bytes([48, 24]) and len(strip) == 2 + 48 * 24 * 4
    png = subprocess.check_output([sys.argv[1], "--files", "thumbnail-png", svg, "128"], timeout=10)
    assert png.startswith(bytes.fromhex("89504e470d0a1a0a"))
    assert int.from_bytes(png[16:20], "big") == 128 and int.from_bytes(png[20:24], "big") == 64
    print("SVG 比例、像素、檔案格狀縮圖與 CLI 縮圖通過", flush=True)
    pdf = Path(tmp, "兩頁.pdf")
    pdf.write_bytes(document())
    first, red = render("preview", pdf, "800x480")
    assert first[0] == "Y" and first[3:5] == ["1", "2"], first
    second, blue = render("pdf-page", pdf, "2", "800x480", first[5])
    assert second[3:] == ["2", "2", first[5]]
    assert red[:4] == bytes.fromhex("0000ff00") and blue[:4] == bytes.fromhex("ff000000")
    print("PDF 逐頁與版本核對通過")
