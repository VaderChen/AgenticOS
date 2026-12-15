"""Strata、純文字補全與生圖共用單一推論時段。"""
import atexit
import base64
import contextlib
import hashlib
import http.client
from collections import OrderedDict
import io
import json
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import zlib

base = Path(__file__).resolve().parent
polystrata = (base / "polystrata").is_dir()
sys.path.insert(0, str(base / ("polystrata" if polystrata else "control")))
from serve import images as images_api, lifeline, server

launcher = "/usr/local/libexec/agenticos-local-ai-server"
upstream_handler = server.make_handler


class UnixHTTP(http.client.HTTPConnection):
    def __init__(self, path, timeout):
        super().__init__("localhost", timeout=timeout)
        self.path = path

    def connect(self):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.settimeout(self.timeout)
        self.sock.connect(self.path)


def flatten_picture(gen, png):
    """直接做 8 位元白底合成，沿用原始 PNG 的附加區塊與壓縮等級。"""
    if png[24:29] != b"\x08\x06\0\0\0":
        return gen._flatten(png)
    try:
        from PIL import Image

        chunks = images_api._png_chunks(png)
        with Image.open(io.BytesIO(png)) as im:
            width, height = im.size
            bg = Image.new("RGB", im.size, "white")
            bg.paste(im, mask=im.getchannel("A"))
            pixels = bg.tobytes()
        stride = width * 3
        # 每一列前置一個 0，沿用 Strata 的 PNG 無濾鏡格式。
        raw = b"\0" + b"\0".join(pixels[i:i+stride] for i in range(0, len(pixels), stride))

        def chunk(tag, data):
            body = tag + data
            return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body))

        output = [png[:8]]
        written = False
        for tag, original in chunks:
            if tag == b"IHDR":
                output.append(chunk(tag, original[8:17] + b"\x02" + original[18:21]))
            elif tag != b"IDAT":
                output.append(original)
            elif not written:
                output.append(chunk(tag, zlib.compress(raw, images_api.FLATTEN_ZLIB_LEVEL)))
                written = True
        return b"".join(output), False
    except (ImportError, OSError, ValueError, AttributeError, SyntaxError):
        return gen._flatten(png)


ROCM_RUN = Path("/opt/agenticos/local-ai/image/rocm-enabled/run")
INT8_FLAG = Path("/opt/agenticos/local-ai/image/dit-int8")


def stream_weights(cfg):
    """權重加上運算空間超出顯存時，優先降低單張載入成本。"""
    if (cfg["backend"] != "cuda" or cfg["args"] != [
            "--backend", "cuda0", "--diffusion-fa", "--mmap", "--rng", "cuda", "--sampler-rng", "cuda"]
            or os.environ.get("AGENTICOS_STRATA_DEVICE") != "CUDA0"
            or os.environ.get("AGENTICOS_IMAGE_PLACEMENT", "auto") != "auto"):
        return False
    try:
        capacity = int(os.environ["AGENTICOS_STRATA_VRAM_MIB"])
        if not 7168 <= capacity <= 8192:
            return False
        weights = sum(Path(cfg[k]).stat().st_size for k in ("diffusion_model", "llm", "vae"))
        if weights + (2 << 30) <= capacity << 20:
            return False
        with open("/proc/meminfo") as memory:
            for line in memory:
                if line.startswith("MemAvailable:"):
                    return int(line.split()[1]) * 1024 >= 2 * weights
    except (KeyError, OSError, TypeError, ValueError, IndexError):
        return False
    return False


def image_command(cfg):
    # 每次請求讀取開關。逐次啟動及失敗回退仍用原設定。
    args = list(cfg["args"])
    if (cfg["backend"] == "cuda" and args[:2] == ["--backend", "cuda0"]
            and "--linear-type" not in args and INT8_FLAG.is_file()):
        args.extend(["--linear-type", "dit=i8"])
    if (cfg["backend"] == "vulkan" and args[:2] == ["--backend", "vulkan0"]
            and Path(cfg["exe"]).parent.parent == ROCM_RUN.parent.parent
            and (cfg.get("model_name") in ("z-image-turbo", "qwen-image-2.1-turbo")
                 or (not cfg.get("model_name") and cfg.get("quant") == "Q4_K_M"))
            and os.access(ROCM_RUN, os.X_OK)):
        args[1] = "rocm0"
        args.extend(["--mmap", "--conv-direct", "auto,vae=on"])
        if "--cache-mode" not in args and (ROCM_RUN.parent.parent / "rocm-fast").is_file():
            args.extend(["--cache-mode", "easycache", "--cache-option", "threshold=0.35,start=0.2,end=0.85"])
        return str(ROCM_RUN), args, "rocm"
    if cfg.get("model_name") in ("uncanny-chroma-v1.3-flash", "ernie-image-turbo-unfiltered-q8") and cfg["backend"] == "vulkan" and "--mmap" not in args:
        args.append("--mmap")
    return cfg["exe"], args, cfg["backend"]


class ImageWorker:
    """在 Strata 已取得 GPU 時段後重用權重。逾時、取消或切回文字時回收顯存。"""

    def __init__(self, gen):
        self.gen = gen
        self.original = gen.run
        self.proc = self.directory = self.timer = None
        self.lock = threading.RLock()
        self.recent = OrderedDict()
        self.recent_bytes = 0

    def close(self):
        with self.lock:
            self.recent.clear()
            self.recent_bytes = 0
            if self.timer:
                self.timer.cancel()
                self.timer = None
            if self.proc:
                proc = self.proc
                if proc.poll() is None:
                    proc.terminate()
                    try:
                        proc.wait(2)
                    except subprocess.TimeoutExpired:
                        proc.kill()
                        proc.wait()
                lifeline.release(proc)
                self.proc = None
            if self.directory:
                self.directory.cleanup()
                self.directory = None

    def expire(self):
        with self.lock:
            if threading.current_thread() is self.timer:
                self.close()

    def start(self, command):
        self.close()
        cfg = self.gen.cfg
        exe, options, _ = command
        if stream_weights(cfg):
            options = [*options, "--offload-to-cpu"]
        self.directory = tempfile.TemporaryDirectory(dir=os.environ["HOME"])
        self.path = self.directory.name + "/sd.sock"
        args = [exe, "--private-server", "--listen-ip", self.path,
                "--diffusion-model", cfg["diffusion_model"], encoder_flag(cfg), cfg["llm"], "--vae", cfg["vae"],
                "--steps", str(images_api.TURBO_STEPS), "--cfg-scale", "1.0", "--sampling-method", "euler",
                *schedule(cfg), *options]
        env = images_api.image_env(cfg)
        env.pop("STRATA_API_KEY", None)
        self.proc = lifeline.popen(args, "image", stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                   stderr=subprocess.STDOUT, text=True, errors="replace", env=env,
                                   cwd=self.directory.name)

        def progress(proc):
            with proc.stdout:
                for line in proc.stdout:
                    step = images_api.STEP_LINE.search(line)
                    if step and self.proc is proc and self.gen.progress:
                        self.gen.progress = tuple(map(int, step.group(1, 2)))
        threading.Thread(target=progress, args=(self.proc,), daemon=True).start()

    def generate(self, job, cancel, deadline):
        # 在背景等候 HTTP，讓主執行緒可以及時中止已斷線的工作。
        done = threading.Event()
        data = []
        path, proc = self.path, self.proc

        def request():
            try:
                with contextlib.closing(UnixHTTP(path, max(1, deadline - time.monotonic()))) as client:
                    while not done.is_set() and proc.poll() is None:
                        try:
                            client.connect()
                            break
                        except (FileNotFoundError, ConnectionRefusedError):
                            client.close()
                            done.wait(0.05)
                    else:
                        return
                    body = {k: job[k] for k in ("prompt", "width", "height", "seed", "steps")}
                    body.update(batch_size=job["n"], cfg_scale=1, sampler_name="Euler")
                    client.request("POST", "/sdapi/v1/txt2img", json.dumps(body), {"Content-Type": "application/json"})
                    with client.getresponse() as response:
                        if response.status == 200:
                            data.append(response.read())
            except (OSError, http.client.HTTPException):
                pass
            finally:
                done.set()

        threading.Thread(target=request, daemon=True).start()
        while True:
            if (cancel and cancel.is_set()) or time.monotonic() >= deadline:
                done.set()
                raise images_api.ImageJobFailed("生圖取消或逾時")
            if done.wait(0.1):
                break
        if not data:
            raise OSError("生圖程序未回應")
        encoded = json.loads(data[0])["images"]
        if not isinstance(encoded, list) or len(encoded) != job["n"]:
            raise ValueError("生圖張數不符")
        size = struct.pack(">II", job["width"], job["height"])
        pictures = [base64.b64decode(item, validate=True) for item in encoded]
        for png in pictures:
            if (not png.startswith(b"\x89PNG\r\n\x1a\n") or not png.endswith(b"IEND\xaeB\x60\x82")
                    or png[16:24] != size):
                raise ValueError("生圖輸出無效")
        return pictures

    def run(self, job, cancel=None):
        # sd-server 會解讀提示中的特殊標記。此類請求、較大的批次及自訂取樣沿用 sd-cli。
        if (job["steps"] != images_api.TURBO_STEPS or job["n"] > 2 or "<" in job["prompt"]
                or max(job["width"], job["height"]) > (1024 if job["n"] == 1 else 512)):
            self.close()
            return self.original(job, cancel)
        gen = self.gen
        started = time.monotonic()
        deadline = started + float(gen.cfg.get("timeout_s") or 3600)
        with self.lock:
            command = image_command(gen.cfg)
            backend = command[2]
            if self.proc is not None and self.command != command:
                self.close()
            warm = self.proc is not None and self.proc.poll() is None
            # 僅同一常駐引擎、相同提示與生成參數可重用。隨機種子在解析請求時已產生。
            key = (hashlib.sha256(job["prompt"].encode()).digest(), job["seed"], job["width"],
                   job["height"], job["steps"], job["n"], job.get("background", "auto"))
            if warm and key in self.recent and not (cancel and cancel.is_set()):
                pictures, alpha = self.recent[key]
                self.recent.move_to_end(key)
                job["alpha_kept"] = alpha
                stats = dict(seconds=0.0, steps=job["steps"], n=job["n"], seed=job["seed"],
                             size=f"{job['width']}x{job['height']}", backend=backend,
                             quant=gen.cfg["quant"], warm=True, cache_hit=True)
                gen.totals["jobs"] += 1
                gen.totals["images"] += len(pictures)
                gen.last = stats
                return list(pictures), stats
            gen.progress = (0, job["steps"])
            try:
                if not warm:
                    self.command = command
                    self.start(command)
                pictures = self.generate(job, cancel, deadline)
            except images_api.ImageJobFailed:
                self.close()
                gen.totals["failed"] += 1
                raise
            except (OSError, ValueError, TypeError, KeyError, IndexError):
                self.close()
                gen._say("生圖程序未就緒，改用 sd-cli")
                return self.original(job, cancel)
            finally:
                gen.progress = None
            if self.timer:
                self.timer.cancel()
            self.timer = threading.Timer(60, self.expire)
            self.timer.daemon = True
            self.timer.start()
        elapsed = time.monotonic() - started
        stats = dict(seconds=round(elapsed, 2), steps=job["steps"], n=job["n"], seed=job["seed"],
                     size=f"{job['width']}x{job['height']}", backend=backend,
                     quant=gen.cfg["quant"], warm=warm, cache_hit=False)
        if job.get("background") != "transparent":
            start = time.monotonic()
            flat = [flatten_picture(gen, png) for png in pictures]
            pictures = [png for png, _ in flat]
            job["alpha_kept"] = any(kept for _, kept in flat)
            stats["flatten_s"] = round(time.monotonic() - start, 3)
        # 最多保存 16 MiB，隨閒置、切換文字或模型時一併釋放，不寫入磁碟。
        with self.lock:
            size = sum(map(len, pictures))
            if self.proc is not None and size <= 16 << 20 and key not in self.recent:
                while self.recent and (len(self.recent) >= 8 or self.recent_bytes + size > 16 << 20):
                    old, _ = self.recent.popitem(last=False)[1]
                    self.recent_bytes -= sum(map(len, old))
                self.recent[key] = (tuple(pictures), job.get("alpha_kept", False))
                self.recent_bytes += size
        gen.totals["jobs"] += 1
        gen.totals["images"] += len(pictures)
        gen.totals["seconds"] += elapsed
        gen.last = stats
        return pictures, stats


def encoder_flag(cfg):
    return "--t5xxl" if cfg.get("model_name") == "uncanny-chroma-v1.3-flash" else "--llm"


def schedule(cfg):
    # 使用引擎內建排程的模型不套用 Qwen-Image 的時間點。
    if cfg.get("model_name") in ("z-image-turbo", "uncanny-chroma-v1.3-flash", "ernie-image-turbo-unfiltered-q8"):
        return []
    return ["--sigmas", cfg.get("sigmas") or images_api.TURBO_SIGMAS]


def configure_images(service):
    gen = service.images
    if gen is None:
        return None
    cfg = gen.cfg
    if not schedule(cfg):
        original = images_api.sd_cli_args
        if not getattr(original, "_agenticos", False):
            def cli_args(cfg, *args, **kwargs):
                command = original(cfg, *args, **kwargs)
                if "--llm" in command:
                    command[command.index("--llm")] = encoder_flag(cfg)
                if not schedule(cfg) and "--sigmas" in command:
                    index = command.index("--sigmas")
                    del command[index:index + 2]
                return command
            cli_args._agenticos = True
            images_api.sd_cli_args = cli_args
    exe = Path(cfg["exe"])
    if (cfg.get("gpu_policy") != "unload" or cfg.get("reload") != "lazy"
            or cfg.get("native") or gen.noise_problem() or gen.vae_problem()
            or cfg.get("noise") == "strata" or cfg.get("vae_decoder") == "strata"
            or not cfg.get("args") or cfg.get("quant") not in ("Q4_K_M", "Q4_K", "Q8_0")
            or not os.access(exe.parent / "engine/sd-server", os.X_OK)):
        return None
    worker = ImageWorker(gen)
    ensure_loaded, unload = service.ensure_loaded, service.unload

    def load_text(*args, **kwargs):
        # ensure_loaded 已持有推論佇列的鎖，因此下一張圖不會在此間隙啟動。
        worker.close()
        return ensure_loaded(*args, **kwargs)

    def release(idle_for=None):
        result = unload(idle_for)
        if idle_for is None and result != "busy":
            worker.close()
        return result

    service.ensure_loaded = load_text
    service.unload = release
    gen.run = worker.run
    atexit.register(worker.close)
    return worker


@contextlib.contextmanager
def llama_socket(cancel):
    with tempfile.TemporaryDirectory(dir=os.environ["HOME"]) as directory:
        path = directory + "/llama.sock"
        proc = lifeline.popen([launcher, "--compat-socket", path], "engine",
                              stdin=subprocess.DEVNULL)
        try:
            deadline = time.monotonic() + 120
            while time.monotonic() < deadline and proc.poll() is None and not cancel.is_set():
                try:
                    with contextlib.closing(UnixHTTP(path, 2)) as client:
                        client.request("GET", "/health")
                        if client.getresponse().status == 200:
                            break
                except OSError:
                    pass
                time.sleep(0.2)
            else:
                raise OSError("純文字補全引擎未就緒")
            yield path
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(10)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
            lifeline.release(proc)
            subprocess.run([launcher, "--register-runtime", str(os.getpid()), os.environ["AGENTICOS_STRATA_BACKEND"],
                            os.environ["AGENTICOS_STRATA_DEVICE"], os.environ["AGENTICOS_STRATA_MODEL_ID"]], check=False)


def make_handler(service):
    worker = configure_images(service)

    class Handler(upstream_handler(service)):
        def _post(self):
            route = self.path.partition("?")[0].rstrip("/")
            if route not in ("/completion", "/v1/completions"):
                return super()._post()
            if not self._authorized() or self._foreign_page():
                return
            body = self._body()
            permit = service.reserve_inference()
            if not permit:
                self._json(503 if permit is None else 429, {"error": {"message": "模型忙碌中"}})
                return
            try:
                cancel = threading.Event()
                self._watch_client(cancel)
                with service._turn(cancel):
                    if worker:
                        worker.close()
                    if service.engine.alive():
                        service.engine.unload()
                    if not polystrata:
                        service._clear_prompt_caches()
                    with llama_socket(cancel) as path, contextlib.closing(UnixHTTP(path, 1800)) as client:
                        client.request("POST", self.path, body, {
                            "Content-Type": self.headers.get("Content-Type", "application/json"),
                            "Authorization": "Bearer " + os.environ["STRATA_API_KEY"]})
                        with client.getresponse() as response:
                            self.send_response(response.status)
                            for name, value in response.getheaders():
                                if name.lower() not in ("connection", "transfer-encoding", "server", "date"):
                                    self.send_header(name, value)
                            self.send_header("Connection", "close")
                            self.close_connection = True
                            self.end_headers()
                            while not cancel.is_set() and (chunk := response.read1(65536)):
                                self.wfile.write(chunk)
                                self.wfile.flush()
            except (OSError, http.client.HTTPException, server.ClientGone):
                if not self.answer_started and not cancel.is_set():
                    self._json(503, {"error": {"message": "純文字補全服務暫時無法使用"}})
            finally:
                service.release_inference()
    return Handler


if __name__ == "__main__":
    server.make_handler = make_handler
    sys.exit(server.main())
