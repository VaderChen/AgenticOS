"""以離線容器模擬已安裝的 Radeon 生圖引擎，核對 MCP 到工作程序的實際參數。"""
import base64
import json
from pathlib import Path
import subprocess
import sys
import tempfile

BASE = "/opt/agenticos/local-ai/image"
ENGINE = r"""#!/bin/sh
set -eu
case "$0" in
    */rocm-enabled/run) expected=rocm0 ;;
    *) expected=vulkan0 ;;
esac
if [ "$1" = --list-devices ]; then
    echo CPU
    if [ "$expected" = vulkan0 ]; then
        echo Vulkan0
    elif [ ! -e /opt/agenticos/local-ai/image/missing ]; then
        printf 'ROCm0\tAMD Radeon 8060S\n'
    fi
    exit
fi
cache=off
conv=off
mapped=no
while [ "$#" -gt 0 ]; do
    case "$1" in
        --backend) device=$2 ;;
        --cache-mode) cache=$2 ;;
        --conv-direct) conv=$2 ;;
        --mmap) mapped=yes ;;
        --init-img) input=$2 ;;
        --prompt-file) job=$(cat "$2") ;;
        -s) seed=$2 ;;
        -o) output=$2 ;;
    esac
    shift
done
test "$seed" = 1024
test ! -e "$output"
test -s "$input"
if [ "$device" = rocm0 ]; then
    test "$expected" = rocm0
    test "$mapped:$conv" = "yes:auto,vae=on"
    if [ "$job" = fast ]; then test "$cache" = easycache; else test "$cache" = off; fi
    case "$job" in
        invalid) echo 'invalid model' >&2; exit 1 ;;
        retry|cpu)
            echo partial > "$output"
            echo 'hipMalloc failed: out of memory' >&2
            exit 1 ;;
    esac
else
    test "$expected" = vulkan0
    test "$conv:$cache" = off:off
    case "$job" in
        retry|cpu) test -s "${output%/*}/rocm.png" ;;
    esac
    if [ "$job:$device" = cpu:vulkan0 ]; then
        echo partial > "$output"
        echo 'VK_ERROR_OUT_OF_DEVICE_MEMORY' >&2
        exit 1
    fi
    if [ "$device" = cpu ]; then test -s "${output%/*}/output.png"; fi
fi
cp "$input" "$output"
"""


def check(binary, platform):
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory:
        root = Path(directory)
        root.chmod(0o755)
        for folder in ("current", "rocm-enabled"):
            (root / folder).mkdir()
            run = root / folder / "run"
            run.write_text(ENGINE)
            run.chmod(0o755)
        (root / "passwd").write_text("agenticos:x:1000:1000:Test:/tmp:/bin/sh\n")
        (root / "current/backend").write_text("radeon\n")
        (root / "photo.png").write_bytes(base64.b64decode(
            "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII="))
        photo = BASE + "/photo.png"
        command = ["docker", "run", "--rm", "-i", "--network", "none", "--pull", "never",
                   "--platform", platform, "-v", f"{binary}:/agenticos:ro",
                   "-v", f"{root}/passwd:/etc/passwd:ro", "-v", f"{root}:{BASE}:ro",
                   "alpine:3.24.4", "/agenticos", "--mcp", "--allow", "local_image_generate"]
        for scenario, expected in [
            ("normal", {"normal": "rocm0", "retry": "vulkan0", "cpu": "cpu", "invalid": None}),
            ("fast", {"fast": "rocm0"}),
            ("missing", {"missing": "vulkan0"}),
            ("custom", {"custom": "vulkan0"}),
            ("off", {"off": "vulkan0"}),
        ]:
            for flag, active in [("rocm-fast", "fast"), ("missing", "missing")]:
                if scenario == active:
                    (root / flag).touch()
                else:
                    (root / flag).unlink(missing_ok=True)
            if scenario == "off":
                (root / "rocm-enabled/run").unlink()
            args = ["--backend", "vulkan0", "--diffusion-fa"]
            if scenario == "custom":
                args.append("--custom")
            (root / "current/images.json").write_text(json.dumps(dict(
                exe=BASE + "/current/run", backend="vulkan", diffusion_model=photo, vae=photo,
                llm=photo, args=args, model_name="z-image-turbo")))
            messages = [dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
                        dict(method="notifications/initialized")]
            for i, job in enumerate(expected, 2):
                request = json.dumps(dict(prompt=job, source=photo, seed=1024, size="768x432"))
                messages.append(dict(id=i, method="tools/call", params=dict(
                    name="local_image_generate", arguments=dict(request=request))))
            payload = "".join(json.dumps(dict(jsonrpc="2.0", **m)) + "\n" for m in messages)
            out = subprocess.check_output(command, input=payload, text=True, timeout=60)
            replies = {r["id"]: r["result"] for r in map(json.loads, out.splitlines())}
            for i, (job, backend) in enumerate(expected.items(), 2):
                result = replies[i]
                assert result["isError"] == (backend is None), (job, result["content"][0])
                if backend:
                    meta = result["structuredContent"]
                    assert (meta["backend"], meta["width"], meta["height"], meta["seed"]) == (
                        backend, 768, 432, 1024), (job, meta)
                    assert result["content"][1]["type"] == "image"
            print(platform, scenario, "生圖後端調度通過", flush=True)


if __name__ == "__main__":
    check(Path(sys.argv[1]).resolve(strict=True), sys.argv[2])
