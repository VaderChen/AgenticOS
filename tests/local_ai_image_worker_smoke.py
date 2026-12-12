#!/usr/bin/env python3
"""以暫存的 Unix socket 模擬生圖，驗證權重重用、取消、釋放與回退。"""
import base64
import json
from pathlib import Path
import runpy
import socketserver
import sys
import tempfile
import threading
from http.server import BaseHTTPRequestHandler
from types import SimpleNamespace
from unittest.mock import patch


class Cancelled(Exception):
    pass


class Backend(BaseHTTPRequestHandler):
    def do_POST(self):
        job = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        assert self.path == "/sdapi/v1/txt2img" and job["steps"] == 8 and job["seed"] == 42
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
        configure = runpy.run_path(str(script))["configure_images"]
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
        worker = configure(service)
        job = dict(prompt="山上的小屋", steps=8, n=1, width=1, height=1, seed=42)
        running = []

        def start():
            running.append(True)
            worker.proc = SimpleNamespace(poll=lambda: None, terminate=running.pop, wait=lambda seconds: None)
            worker.path = str(root / "test.sock")

        worker.start = start
        with socketserver.UnixStreamServer(str(root / "test.sock"), Backend) as server:
            threading.Thread(target=server.serve_forever, daemon=True).start()
            try:
                assert gen.run(job)[1]["warm"] is False
                assert gen.run(job)[1]["warm"] is True and len(running) == 1
                pair, stats = gen.run(dict(job, n=2))
                assert len(pair) == stats["n"] == 2 and stats["warm"]
                assert gen.totals["images"] == 4 and gen.totals["jobs"] == 3
                assert service.ensure_loaded() == "chat" and not running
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
            finally:
                worker.close()
                server.shutdown()
    print("生圖工作程序測試通過")


if __name__ == "__main__":
    main()
