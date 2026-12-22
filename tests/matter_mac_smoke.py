"""使用隔離的 IPv6 虛擬燈具，從本機 Mac App 操作 Matter 完整流程。"""
from pathlib import Path
import argparse
import contextlib
import json
import os
import secrets
import socketserver
import subprocess
import tempfile
import threading
import time


def docker(*args, **opts):
    return subprocess.run(["docker", *args], check=True, capture_output=True, timeout=20, **opts).stdout


@contextlib.contextmanager
def laboratory(folder, guest):
    name = "aos-matter-" + secrets.token_hex(6)
    docker("network", "create", "--internal", "--ipv6", name)
    try:
        cid = docker("run", "--init", "--detach", "--name", name, "--network", name,
                     "-v", f"{folder}:/test:ro", "-v", f"{guest}:/usr/bin/agenticos:ro",
                     "-w", "/test", "-e", "HOME=/tmp", "-e", "AGENTICOS_MATTER_SMOKE=1",
                     "-e", "AGENTICOS_MATTER_MAC=1", "node:22-alpine", "timeout", "180",
                     "node", "matter_smoke.mjs").decode().strip()
        try:
            for _ in range(60):
                if docker("inspect", "-f", "{{.State.Running}}", cid).strip() != b"true":
                    raise RuntimeError("虛擬燈具提前結束")
                try:
                    code = docker("exec", cid, "cat", "/tmp/fixture")
                except subprocess.CalledProcessError:
                    time.sleep(.5)
                    continue
                assert len(code) == 11 and code.isdigit()
                yield cid, code
                docker("exec", cid, "touch", "/tmp/verified")
                assert docker("wait", cid).strip() == b"0"
                print(docker("logs", cid).decode().strip())
                return
            raise RuntimeError("虛擬燈具未就緒")
        finally:
            docker("rm", "-f", cid)
    finally:
        docker("network", "rm", name)


def verify_long_home(app, lab):
    """使用空白個人目錄，核對 macOS socket 路徑超過上限時仍可連線。"""
    with tempfile.TemporaryDirectory(prefix="aos-matter-", dir="/tmp") as tmp:
        home = Path(tmp) / ("控制器測試帳號" * 6)
        home.mkdir(mode=0o700)
        socket_path = home / "Library/Application Support/AgenticOS/Matter/control.sock"
        assert len(os.fsencode(socket_path)) > 104
        env = dict(os.environ, HOME=str(home), XDG_DATA_HOME=str(home))
        helper = app / "Contents/Helpers/agenticos-apple-tools"

        def status():
            data = subprocess.check_output([helper, "--matter", "status"], env=env, timeout=8)
            return json.loads(data)

        assert status() == {"running": False}
        controller = subprocess.Popen(["node", lab / "service.mjs"], env=env, cwd=home)
        try:
            for _ in range(80):
                assert controller.poll() is None
                if socket_path.is_socket() and status().get("running"):
                    break
                time.sleep(.2)
            assert status() == {"running": True, "busy": False, "paired": 0}
            assert socket_path.stat().st_mode & 0o777 == 0o600
        finally:
            controller.terminate()
            try:
                controller.wait(timeout=10)
            except subprocess.TimeoutExpired:
                controller.kill()
                controller.wait()
        assert status() == {"running": False}
        print("Mac 長路徑帳號的本機控制器、私人 socket 與結束清理通過", flush=True)


def verify(app, root, lab, guest):
    verify_long_home(app, lab)
    # 只轉送測試帳號之 Unix socket。沒有對外開放的 TCP 埠或主機控制器連線。
    with laboratory(lab, guest) as (cid, code), tempfile.TemporaryDirectory(prefix="aos-matter-", dir="/tmp") as tmp:
        home = Path(tmp)
        directory = home / "Library/Application Support/AgenticOS/Matter"
        directory.mkdir(parents=True, mode=0o700)
        (home / "fixture").write_bytes(code)
        actions = []

        class Forward(socketserver.StreamRequestHandler):
            def handle(self):
                data = self.rfile.readline(1025)
                assert 0 < len(data) <= 1024 and data.endswith(b"\n")
                action = json.loads(data)["action"]
                assert action in ("list", "discover", "pair", "on", "brightness", "off", "unpair")
                actions.append(action)
                print("Matter", action, flush=True)
                bridge = """
                    const conn = require("node:net").createConnection("/run/agenticos-matter/control.sock");
                    process.stdin.pipe(conn,{end:false});
                    conn.pipe(process.stdout);
                """
                self.wfile.write(docker("exec", "-i", "--user", "1000:1000", cid, "node", "-e", bridge, input=data))

        with socketserver.UnixStreamServer(str(directory / "control.sock"), Forward) as server:
            threading.Thread(target=server.serve_forever, daemon=True).start()
            try:
                env = dict(os.environ, AGENTICOS_NATIVE_SMOKE_ROOT=str(root), AGENTICOS_NATIVE_SMOKE_PHASE="matter-a",
                           AGENTICOS_SMOKE_MATTER_HOME=str(home))
                result = subprocess.run([app / "Contents/MacOS/AgenticOS", "-appResolution", "720p"], env=env, timeout=140)
                report = json.loads((root / "matter-a.json").read_text())
                print(report, flush=True)
                assert result.returncode == 0 and report["success"]
                assert [a for a in actions if a != "list"] == ["discover", "pair", "on", "brightness", "off", "unpair"]
            finally:
                server.shutdown()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ["app", "root", "lab", "guest"]:
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    assert (args.root / "Environments").is_dir() and not (args.root / "matter-a.json").exists()
    verify(*(p.resolve() for p in [args.app, args.root, args.lab, args.guest]))
