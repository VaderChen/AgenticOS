"""讀取離線虛擬機測試的階段用量，另存序列埠傳回的原始 PNG。"""
import base64
from pathlib import Path
import sys


def report(directory):
    used = {}
    phase = None
    frames = 0
    for line in (directory / "console.log").read_bytes().splitlines():
        if line.startswith(b"APKLAYER_USAGE_KiB "):
            phase = line.split()[-1].decode("ascii")
        elif phase and line.startswith(b"/dev/vda "):
            used[phase] = int(line.split()[2])
            phase = None
        elif line.startswith(b"iVBORw0KGgo"):
            data = base64.b64decode(line, validate=True)
            # 只核對結尾區塊，保留上游原始 CRC。
            if data[-12:-4] != bytes(4) + b"IEND":
                raise ValueError("PNG 資料不完整")
            frames += 1
            path = directory / f"frame-{frames}.png"
            if not path.exists():
                with path.open("xb") as output:
                    output.write(data)
    if "before" not in used or "setup" not in used:
        raise ValueError("缺少執行環境初始化前後的容量紀錄")
    print(f'初始化增加 {(used["setup"] - used["before"])/1024:.1f} MiB')
    for name, label in [("installed", "首次取得視窗"), ("running", "延後取樣"), ("stopped", "未取得持續畫面")]:
        if name in used:
            print(f'{label}較初始化後增加 {(used[name] - used["setup"])/1024:.1f} MiB')
    print(f"取得 {frames} 張圖，請檢查畫面內容")


if __name__ == "__main__":
    report(Path(sys.argv[1]))
