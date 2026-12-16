"""由 Shiraz 0.372.1 的瀏覽器封裝器及啟動器建置獨立 Linux 工具。"""
from pathlib import Path
import hashlib
import os
import subprocess
import sys
import tempfile

if len(sys.argv) != 4 or sys.argv[2] not in ("arm64", "amd64"):
    sys.exit("用法：python3 build-shiraz.py Shiraz原始碼 arm64|amd64 輸出檔")
src = Path(sys.argv[1]) / "go-wasm"
digests = {
    "main.go": "2a6a3b8167ddf75ef3cec7b06e1258a32afd590422704fee5810ef1223e1e9ef",
    "manifest.go": "7bfc57b47a896d3bb3bfcdaf2d0d33cb9839582589fca247ac0e6b82cb11c0f3",
    "resources.go": "177cc90b8e1f04bd620f3d4f6b0376435c2872c176f8378f647cd52a70b2eb8b",
    "android_attributes.go": "2f37aef3b2bf4ee725035ea189ee409d9ed652ad1bd82f18b6204a230585adcb",
    "launcher/main.go": "3dd330160c739f2bb51f380dc4ef8e33b2f3cec8ad7b593f8ac7f17d06d862b8",
}
with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    for name, digest in digests.items():
        data = (src / name).read_bytes()
        if hashlib.sha256(data).hexdigest() != digest:
            sys.exit(f"不相容的 Shiraz 原始碼 {name}")
        if name == "main.go":
            code = data.decode().split("func bytesFromJS")[0]
            for lib in ("encoding/base64", "encoding/hex", "syscall/js"):
                code = code.replace(f'"{lib}"', "")
            (root / name).write_text(code)
        elif name == "launcher/main.go":
            code = data.decode()
            overlay = code[code.index("func permitted"):code.index("func run()")]
            adapter = Path(__file__).with_name("shiraz.go.in").read_text()
            (root / "adapter.go").write_text(adapter + overlay)
        else:
            (root / name).write_bytes(data)
    subprocess.run(["go", "build", "-trimpath", "-ldflags=-s -w", "-o",
                    str(Path(sys.argv[3]).absolute()), "."], cwd=root, check=True,
                   env=dict(os.environ, GOOS="linux", GOARCH=sys.argv[2], CGO_ENABLED="0",
                            GO111MODULE="off", GOWORK="off", GOPROXY="off"))
