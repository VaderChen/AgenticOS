"""以 Linux 桌面、Rust Session 與固定輸出的離線引擎測試連續生圖。"""
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib


def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


platform, service, unit, desktop, fonts = sys.argv[1:]
with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory:
    root = Path(directory)
    header = struct.pack(">IIBBBBB", 768, 432, 8, 2, 0, 0, 0)
    rows = (b"\0" + b"\x33\x77\xaa" * 768) * 432
    (root / "wide.png").write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header)
                                    + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))
    (root / "passwd").write_text("agenticos:x:1000:1000:Test:/tmp:/bin/sh\n")
    (root / "engine").write_text("""#!/bin/sh
set -eu
test "$(id -u)" = 1000
input=
while [ "$#" -gt 0 ]; do
    case "$1" in
        -o) output=$2 ;;
        -W) test "$2" = 768 ;;
        -H) test "$2" = 432 ;;
        --init-img) input=$2 ;;
    esac
    shift
done
if [ -f /private-edit ]; then
    test -s "$input"
else
    test -z "$input"
fi
cp /wide.png "$output"
""")
    (root / "engine").chmod(0o755)
    models = "/opt/agenticos/local-ai/image"
    slot = root / "z-image"
    slot.mkdir()
    (slot / "ready").touch()
    (slot / "images.json").write_text(json.dumps(dict(
        exe="/engine", diffusion_model="/wide.png", llm="/wide.png", vae="/wide.png",
        args=[], model_name="z-image-turbo")))
    # 僅在隔離測試容器模擬已安裝清單，對談由測試 Model 回覆。
    local = root / "models"
    local.mkdir()
    for model in json.loads(Path("linux/installer/local-models.json").read_text()):
        if model["alias"] not in ("Qwen4-35B-A3B", "Qwen3-0.6B"):
            continue
        folder = local if model["id"] == "qwen3-0.6b" else local / model["id"]
        folder.mkdir(exist_ok=True)
        for weight in model["files"]:
            (folder / Path(weight["path"]).name).symlink_to("/wide.png")
    (root / "provider").write_text(json.dumps(dict(
        provider="local", base="http://127.0.0.1:17865/v1", model="Qwen3-0.6B", key="0"*64)))
    command = ["docker", "run", "--rm", "--pull", "never", "--network", "none",
               "--platform", platform, "--user", "1000:1000", "-w", "/tmp",
               "-e", "HOME=/tmp", "-e", "AGENTICOS_PROVIDER_FILE=/tmp/provider.json", "-e", "AOS_TEST_IMAGE_BINARY=/agenticos"]
    for path, target in [(service, "/agenticos"), (unit, "/unit"), (desktop, "/desktop-test"),
                         (fonts, "/fonts"), (slot, models + "/z-image"), (root / "passwd", "/etc/passwd"),
                         (root / "wide.png", "/wide.png"), (root / "engine", "/engine"),
                         (local, "/var/lib/agenticos-local-ai"), (root / "provider", "/provider")]:
        command.extend(["-v", f"{Path(path).resolve(strict=True)}:{target}:ro"])
    subprocess.run(command + ["alpine:3.24.4", "sh", "-ec",
                               'umask 077; cp /provider /tmp/provider.json; exec /unit "$@"',
                               "sh", "--ignored", "--exact",
                               "session::tests::desktop_composer_session", "--nocapture"],
                   check=True, timeout=90)

    # 模擬站台由系統帳號保存私人附件，生圖程序必須降權。
    command[command.index("1000:1000")] = "0:0"
    command.extend(["-v", f"{(root / 'wide.png').resolve()}:/private-edit:ro"])
    subprocess.run(command + ["alpine:3.24.4", "/unit", "--ignored", "--exact",
                               "session::tests::private_image_retry", "--nocapture"],
                   check=True, timeout=90)
