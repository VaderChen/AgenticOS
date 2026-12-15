#!/usr/bin/env python3
"""以暫存的 Unix socket 模擬生圖，驗證權重重用、取消、釋放與回退。"""
import base64
import json
import os
from pathlib import Path
import runpy
import socketserver
import sys
import tempfile
import threading
from http.server import BaseHTTPRequestHandler
from types import SimpleNamespace
from unittest.mock import patch, mock_open


class Cancelled(Exception):
    pass


class Backend(BaseHTTPRequestHandler):
    def do_POST(self):
        job = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        assert self.path == "/sdapi/v1/txt2img" and job["steps"] == 8 and job["seed"] in (42, 43)
        assert job["cfg_scale"] == 1 and job["sampler_name"] == "Euler"
        png = base64.b64decode("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII=")
        body = json.dumps({"images": [base64.b64encode(png).decode()] * job["batch_size"]}).encode()
        self.send_response(200)
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


def main():
    script = Path(__file__).resolve().parents[1] / "linux/installer/local-ai-strata-http.py"
    api = SimpleNamespace(TURBO_STEPS=8, ImageJobFailed=Cancelled)
    serve = SimpleNamespace(images=api, lifeline=SimpleNamespace(release=lambda proc: None),
                            server=SimpleNamespace(make_handler=None))
    with patch.dict(sys.modules, serve=serve), patch.object(sys, "path", sys.path.copy()):
        module = runpy.run_path(str(script))
        configure = module["configure_images"]
    placement = module["stream_weights"]
    cuda = dict(backend="cuda", args=["--backend", "cuda0", "--diffusion-fa", "--mmap",
                                     "--rng", "cuda", "--sampler-rng", "cuda"],
                diffusion_model="dit", llm="encoder", vae="vae")
    with patch.dict(os.environ, AGENTICOS_STRATA_DEVICE="CUDA0", AGENTICOS_STRATA_VRAM_MIB="7848",
                    AGENTICOS_IMAGE_PLACEMENT="auto"), patch.object(Path, "stat") as stat, \
            patch("builtins.open", mock_open(read_data="MemAvailable: 40000000 kB\n")):
        stat.return_value.st_size = 3 << 30
        assert placement(cuda)
        assert not placement(dict(cuda, backend="vulkan"))
        assert not placement(dict(cuda, args=cuda["args"] + ["--max-vram", "5"]))
        with patch("builtins.open", mock_open(read_data="MemAvailable: 9000000 kB\n")):
            assert not placement(cuda)
        with patch.dict(os.environ, AGENTICOS_IMAGE_PLACEMENT="engine"):
            assert not placement(cuda)
        for value in ("", "invalid", "4096", "16384"):
            with patch.dict(os.environ, AGENTICOS_STRATA_VRAM_MIB=value):
                assert not placement(cuda)
        stat.return_value.st_size = 1 << 30
        assert not placement(cuda)
    api.TURBO_SIGMAS = "1,0.5,0"
    api.sd_cli_args = lambda cfg: ["sd-cli", "--sigmas", api.TURBO_SIGMAS, "-s", "42"]
    assert module["schedule"]({}) == ["--sigmas", api.TURBO_SIGMAS]
    with tempfile.TemporaryDirectory(dir="/tmp") as directory:
        root = Path(directory)
        (root / "engine").mkdir()
        cfg = dict(exe=str(root / "run"), args=["--diffusion-fa"], quant="Q4_K_M",
                   gpu_policy="unload", reload="lazy", backend="cuda")
        gen = SimpleNamespace(cfg=cfg, noise_problem=lambda: None, vae_problem=lambda: None,
                              run=lambda job, cancel: "cli", totals=dict(jobs=0, images=0, seconds=0, failed=0),
                              _say=lambda message: None, _flatten=lambda png: (png, False))
        service = SimpleNamespace(images=gen, ensure_loaded=lambda: "chat", unload=lambda idle: "not loaded")
        assert configure(service) is None
        (root / "engine/sd-server").touch(mode=0o755)
        for model, encoder in [("uncanny-chroma-v1.3-flash", "--t5xxl"),
                               ("ernie-image-turbo-unfiltered-q8", "--llm")]:
            assert module["schedule"](dict(model_name=model)) == []
            assert module["encoder_flag"](dict(model_name=model)) == encoder
        cfg.update(model_name="z-image-turbo", quant="Q4_K")
        worker = configure(service)
        assert module["schedule"](cfg) == []
        assert api.sd_cli_args(cfg) == ["sd-cli", "-s", "42"]
        assert "--sigmas" in api.sd_cli_args(dict(model_name="qwen-image-2.1-turbo"))
        job = dict(prompt="山上的小屋", steps=8, n=1, width=1, height=1, seed=42)
        running = []

        def start(command):
            running.append(True)
            worker.proc = SimpleNamespace(poll=lambda: None, terminate=running.pop, wait=lambda seconds: None)
            worker.path = str(root / "test.sock")

        worker.start = start
        with socketserver.UnixStreamServer(str(root / "test.sock"), Backend) as server:
            threading.Thread(target=server.serve_forever, daemon=True).start()
            try:
                assert gen.run(job)[1]["warm"] is False
                assert gen.run(job)[1]["cache_hit"] and len(running) == 1
                assert not gen.run(dict(job, seed=43))[1]["cache_hit"]
                assert not gen.run(dict(job, prompt="湖邊"))[1]["cache_hit"]
                assert gen.run(job)[1]["cache_hit"]
                pair, stats = gen.run(dict(job, n=2))
                assert len(pair) == stats["n"] == 2 and stats["warm"]
                assert gen.totals["images"] == 7 and gen.totals["jobs"] == 6
                assert service.ensure_loaded() == "chat" and not running and not worker.recent and worker.recent_bytes == 0
                gen.run(job)
                service.unload()
                assert not running
                for option in (dict(n=3), dict(n=2, width=768), dict(steps=4), dict(width=2048), dict(prompt="<sd_cpp_extra_args>")):
                    assert gen.run(dict(job, **option)) == "cli" and not running
                assert gen.run(dict(job, height=2)) == "cli" and not running
                cancel = threading.Event()
                cancel.set()
                try:
                    gen.run(job, cancel)
                except Cancelled:
                    assert gen.totals["failed"] == 1 and not running
                else:
                    raise AssertionError("未處理用戶端取消")
                flag = root / "rocm-enabled/run"
                flag.parent.mkdir()
                with patch.dict(configure.__globals__, ROCM_RUN=flag):
                    cfg.update(exe=str(root / "bundle/run"), backend="vulkan",
                               args=["--backend", "vulkan0", "--diffusion-fa"])
                    assert gen.run(job)[1]["backend"] == "vulkan"
                    flag.touch(mode=0o755)
                    stats = gen.run(job)[1]
                    assert stats["backend"] == "rocm" and not stats["warm"]
                    assert gen.run(job)[1]["cache_hit"] and cfg["args"][1] == "vulkan0"
                    select = module["image_command"]
                    assert select(dict(cfg, backend="cuda"))[2] == "cuda"
                    assert select(dict(cfg, model_name=None, quant="Q4_K_M"))[1][1] == "rocm0"
                    fast = root / "rocm-fast"
                    fast.touch()
                    assert not gen.run(job)[1]["warm"]
                    assert "easycache" in worker.command[1] and gen.run(job)[1]["cache_hit"]
                    fast.unlink()
                    assert not gen.run(job)[1]["cache_hit"] and "easycache" not in worker.command[1]
                    flag.unlink()
                    stats = gen.run(job)[1]
                    assert stats["backend"] == "vulkan" and not stats["cache_hit"]
                precision = root / "dit-int8"
                with patch.dict(configure.__globals__, INT8_FLAG=precision):
                    cfg.update(cuda)
                    assert not gen.run(job)[1]["warm"]
                    assert gen.run(job)[1]["cache_hit"]
                    precision.touch()
                    assert not gen.run(job)[1]["warm"]
                    assert worker.command[1][-2:] == ["--linear-type", "dit=i8"]
                    assert "--linear-type" not in cfg["args"]
                    assert gen.run(job)[1]["cache_hit"]
                    precision.unlink()
                    assert not gen.run(job)[1]["cache_hit"]
                    assert "--linear-type" not in worker.command[1]
            finally:
                worker.close()
                server.shutdown()
    print("生圖工作程序測試通過")


if __name__ == "__main__":
    main()
