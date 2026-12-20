#!/usr/bin/env python3
"""在 8060S 重播首頁四組問答。以一般推論帳號執行，不修改安裝的模型或常駐服務。"""
import argparse
import csv
import os
import secrets
import socket
import subprocess
import sys
import tempfile
import time
import urllib.request
from pathlib import Path

ROOT = Path("/opt/agenticos/local-ai")
WEIGHTS = Path("/var/lib/agenticos-local-ai")
RUNTIME = ROOT / "runtime/llama-server-avx2"
DRAFT = ROOT / "drafts/dspark-Inkling-2-Mini-Q8_0.gguf"
ROCM = "/usr/local/sbin/agenticos-inkling-rocm"
DRIVER = Path(__file__).with_name("benchmark-local-desktop.py").resolve()
MODELS = {
    "qwen": ("Qwen4-35B-A3B", "qwen4-35b-a3b/Qwen4-35B-A3B-UD-Q4_K_M-00001-of-00002.gguf", 16384),
    "ink": ("Inkling-2-Mini", "inkling-2-mini/Inkling-2-Mini-IQ4_NL.gguf", 8192),
}
VARIANTS = {"qwen": "gfxvalue2", "ink": "ds2comboV"}


def launch(model, optimized, port, key):
    alias, weights, context = MODELS[model]
    hip = model == "ink" and optimized
    args = [ROCM, "run"] if hip else [str(RUNTIME)]
    args += ["--model", str(WEIGHTS / weights), "--alias", alias, "--port", str(port),
             "--host", "127.0.0.1", "--parallel", "1", "--jinja", "--no-ui",
             "--ctx-size", str(context), "--cache-ram", "1536", "--load-mode", "mmap",
             "--device", "ROCm0" if hip else "Vulkan0", "--fit", "on", "--fit-target", "1024",
             "--n-gpu-layers", "auto", "--batch-size", "2048", "--ubatch-size", "512"]
    env = {k: os.environ[k] for k in ("HOME", "XDG_CACHE_HOME", "PATH", "LANG") if k in os.environ}
    env["LLAMA_API_KEY"] = key
    if model == "ink":
        args += ["--no-op-offload", "--chat-template-file", "/usr/local/libexec/local-ai-inkling-direct.jinja"]
    else:
        args += ["--lazy-mode", "on"]
    if optimized:
        if hip:
            args += ["--spec-type", "draft-dspark", "--spec-draft-n-max", "2",
                     "-md", str(DRAFT), "-ngld", "99", "--threads", "1"]
        else:
            env["GGML_VK_ALLOW_GRAPHICS_QUEUE"] = "1"
            args += ["--spec-type", "draft-mtp", "--spec-draft-n-max", "2"]
        args += ["--flash-attn", "on", "--cache-type-k", "f16", "--cache-type-v", "q8_0"]
    return args, env


def wait_ready(proc, port, key):
    client = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    request = urllib.request.Request(f"http://127.0.0.1:{port}/health",
                                     headers={"Authorization": "Bearer " + key})
    until = time.monotonic() + 240
    while time.monotonic() < until:
        if proc.poll() is not None:
            raise RuntimeError("引擎啟動失敗，請檢查該輪紀錄")
        try:
            with client.open(request, timeout=3) as response:
                if response.status == 200:
                    return
        except OSError:
            pass
        time.sleep(.5)
    raise TimeoutError("引擎未就緒")


def run(out, model, optimized):
    variant = VARIANTS[model] if optimized else "base"
    profile = f"vram48-{model}-{variant}"
    print(time.strftime("%T"), profile, flush=True)
    with tempfile.TemporaryDirectory(dir=out) as d, (out / (profile + ".log")).open("x") as log:
        key_file = Path(d) / "key"
        key = secrets.token_hex(32)
        key_file.write_text(key)
        with socket.socket() as sock:
            sock.bind(("127.0.0.1", 0))
            port = sock.getsockname()[1]
        args, env = launch(model, optimized, port, key)
        proc = subprocess.Popen(args, env=env, stdout=log, stderr=subprocess.STDOUT)
        try:
            wait_ready(proc, port, key)
            cmd = [sys.executable, str(DRIVER), "--port", str(port), "--key-file", str(key_file),
                   "--platform", "amd", "--model", MODELS[model][0], "--profile", profile,
                   "--output", str(out / (profile + ".csv")),
                   "--phase-output", str(out / (profile + "-phases.csv"))]
            subprocess.run(cmd + (["--draft"] if optimized else []), check=True, timeout=600)
            with (out / (profile + ".csv")).open(encoding="utf-8-sig") as f:
                rows = list(csv.DictReader(f))
            if len(rows) != 5 or any(r["基本檢查通過"] != "True" or r["思考串流"] != "是" for r in rows):
                raise ValueError("題數、回答或思考串流不符")
            print(time.strftime("%T"), "五題通過", [r["生成token每秒"] for r in rows], flush=True)
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=20)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("model", choices=MODELS)
    parser.add_argument("variant", choices=["base", "optimized"])
    parser.add_argument("output", type=Path)
    options = parser.parse_args()
    if os.geteuid() == 0:
        parser.error("請使用一般推論帳號")
    os.umask(0o077)
    options.output.mkdir(exist_ok=True)
    run(options.output.resolve(), options.model, options.variant == "optimized")
