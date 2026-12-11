"""將舊版純文字補全交給系統的 llama.cpp，與 Strata 共用單一推論時段。"""
import contextlib
import http.client
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import threading
import time

base = Path(__file__).resolve().parent
polystrata = (base / "polystrata").is_dir()
sys.path.insert(0, str(base / ("polystrata" if polystrata else "control")))
from serve import lifeline, server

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
