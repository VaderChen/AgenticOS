"""驗證真正的 ARM64 顯示服務、工作階段隔離和重開後的瀏覽器資料。"""
from pathlib import Path
import argparse
import errno
import json
import os
import re
import resource
import subprocess
import select
import socket
import sys
import tempfile
import time

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("archive", type=Path, nargs="?", help="搭配工作區 Python 模組的瀏覽器封裝")
parser.add_argument("--app", type=Path, help="直接測試指定 Mac App 內的模組、引擎與瀏覽器封裝")
parser.add_argument("--tabs", action="store_true", help="用完整 Chrome 驗證兩個分頁的互動與畫面")
parser.add_argument("--shared-runtime", action="store_true", help="在支援 APFS 複製的 Mac，以第二套獨立環境開啟 Chrome")
parser.add_argument("--incremental", action="store_true", help="依桌面的 RFB 增量更新通知量測，搭配 --tabs")
parser.add_argument("--full-frame", choices=("desktop", "raw"), nargs="?", const="desktop",
                    help="接收 960×520 視窗的增量更新，預設使用桌面像素編碼，指定 raw 則只用原始像素")
parser.add_argument("--rounds", type=int, default=1, help="完整視窗點擊與按鍵輪數，1 到 30")
parser.add_argument("--gpu-probe", choices=("angle", "vulkan"),
                    help="以獨立程序測試 Chrome 的 ANGLE 或 Vulkan 繪圖，搭配 --app 和 --tabs")
parser.add_argument("--trace-child", action="store_true", help=argparse.SUPPRESS)
args = parser.parse_args()
if bool(args.app) == bool(args.archive):
    parser.error("請指定 --app 或瀏覽器封裝路徑，兩者擇一")
if args.shared_runtime and not args.app:
    parser.error("--shared-runtime 需要指定 --app")
if (args.incremental or args.full_frame) and not args.tabs:
    parser.error("--incremental 或 --full-frame 需搭配 --tabs")
if not 1 <= args.rounds <= 30 or (not args.tabs and args.rounds != 1):
    parser.error("指定輪數需搭配 --tabs 且介於 1 到 30")
if args.gpu_probe and not (args.app and args.tabs):
    parser.error("--gpu-probe 需搭配 --app 及 --tabs")


def graphics_probe():
    # 在載入圖形程式庫前設定追蹤。獨立程序結束後才能統計完整的原生輸出。
    env = dict(os.environ, MVK_CONFIG_TRACE_VULKAN_CALLS="1", MVK_CONFIG_LOG_LEVEL="3")
    run = subprocess.run([sys.executable, "-IBu", __file__, *sys.argv[1:], "--trace-child"],
                         env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         text=True, errors="replace", timeout=360)
    log = run.stdout
    if run.returncode:
        print(log[-3000:], file=sys.stderr)
        return 1
    devices = sorted(set(re.findall(r"Created VkDevice to run on GPU (.+?) with ", log)))
    submits = log.count("[mvk-trace] vkQueueSubmit")
    draws = log.count("[mvk-trace] vkCmdDraw")
    exits = log.count("Exiting GPU process due to errors")
    results = dict(re.findall(r"AOS_WEBGL (webgl2?) (missing|pass|mismatch)", log))
    passed = (devices and submits and not exits and
              ("pass" in results.values() if args.gpu_probe == "angle" else draws > 0))
    print(json.dumps({"backend": args.gpu_probe, "devices": devices, "webgl": results,
                      "queueSubmits": submits, "drawCommands": draws, "gpuInitExits": exits,
                      "gles3Failed": "eglCreateContext ES 3.0 failed" in log,
                      "interactionPassed": True, "hardwareVerified": bool(passed)}, ensure_ascii=False))
    return 0 if passed else 2


if args.gpu_probe and not args.trace_child:
    sys.exit(graphics_probe())

if args.app:
    runtime = (args.app / "Contents/Resources/Arm64Userland").resolve(strict=True)
    engine = runtime / "unicorn/lib/libunicorn.2.dylib"
    args.archive = runtime / "BrowserRuntime.tar.zst"
    if not args.archive.is_file():
        args.archive = runtime / "BrowserRuntime.tar.gz"
    for item in (engine, args.archive, runtime / "browser_session.py", runtime / "linuxarm64.py"):
        if not item.is_file():
            parser.error(f"App 缺少測試所需檔案 {item}")
    os.environ["LIBUNICORN_PATH"] = str(engine.parent)
    sys.path.insert(0, str(runtime))
    from unicorn.unicorn_py3.unicorn import uclib
    if not engine.samefile(uclib._name):
        raise RuntimeError("未載入指定 App 的 ARM64 引擎")
else:
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))

import browser_session
from linuxarm64 import File, LinuxProcess, unpack_embedded, host_poller, ExternalVolumes, SocketState


def graphics_load(process, binary, arguments, environment=None, executable=None):
    # 只變更測試頁主程序的繪圖參數。保留沙箱與禁止軟體模擬 WebGL 的設定。
    if executable == "/opt/google/chrome/chrome" and "--new-window" in arguments:
        options = (["--use-gl=angle", "--use-angle=vulkan", "--enable-features=Vulkan,VulkanFromANGLE"]
                   if args.gpu_probe == "angle" else
                   ["--use-gl=disabled", "--enable-features=Vulkan", "--disable-vulkan-surface"])
        arguments = list(arguments)
        index = arguments.index("--disable-gpu")
        arguments[index:index+1] = [*options, "--enable-logging=stderr", "--use-vulkan=native",
                                    "--enable-gpu-rasterization"]
    return original_load(process, binary, arguments, environment, executable)


WEBGL_PROBE = """
for (const api of ['webgl2', 'webgl']) {
    const gl = document.createElement('canvas').getContext(api);
    let result = 'missing';
    if (gl) {
        gl.clearColor(0.25, 0.5, 1, 1);
        gl.clear(gl.COLOR_BUFFER_BIT);
        const pixel = new Uint8Array(4);
        gl.readPixels(0, 0, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, pixel);
        result = gl.getError() === gl.NO_ERROR && pixel.join() === '64,128,255,255' ? 'pass' : 'mismatch';
    }
    console.log('AOS_WEBGL ' + api + ' ' + result);
}
"""


def check(folder):
    leader = LinuxProcess(folder, folder)
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as tcp:
            leader.uc.mem_map(0x80000, 4096)
            leader.descriptors[3] = File("socket", tcp.fileno(), device=SocketState(2, 1, 6, False))
            try:
                for option, value in ((4, 60), (5, 10), (6, 4)):
                    leader.put(0x80000, "<ii", value, 4)
                    assert leader.setsockopt(3, 6, option, 0x80000, 4) == 0
                    assert leader.getsockopt(3, 6, option, 0x80008, 0x80004) == 0
                    assert leader.get(0x80008, "<i") == (value,)
            finally:
                del leader.descriptors[3]
        server = leader.new_process(next(leader.identifiers), leader.pid)
        leader.processes[server.pid] = server
        server.volumes = ExternalVolumes()
        session = server.browser_session = browser_session.BrowserSession(server)
        desktop, endpoint = socket.socketpair()
        with desktop, endpoint:
            endpoint.setblocking(False)
            session.start(server, endpoint.fileno(), unpack_embedded)
            endpoint.close()
            assert server.unix_names is not leader.unix_names and server.root != leader.root
            deadline = time.monotonic() + 60
            observed = {}
            while not select.select([desktop], [], [], 0)[0]:
                assert time.monotonic() < deadline, "顯示服務逾時"
                waiting = {}
                for process in tuple(leader.processes.values()):
                    if process is leader or process.pid == session.chrome_pid:
                        continue
                    process.step(waiting, observed, {})
                    if process.stopped or process.status is not None:
                        assert process is not server, (process.status, process.stopped)
                        leader.retire(process)
                observed = dict(host_poller(waiting).poll(0)) if waiting else {}
            desktop.settimeout(1)
            assert desktop.recv(12) == b"RFB 003.008\n"
            assert session.chrome_pid in leader.processes
            browser = leader.processes[session.chrome_pid]
            assert browser.root == server.root
            shared = [item for item, _ in browser.host_mappings if item.readonly_file]
            assert shared and session.images
            child = leader.processes[browser.fork(17, 0)]
            mib = 1 << 20
            assert server.uc.ctl_get_tcg_buffer_size() == 16 * mib
            assert child.uc.ctl_get_tcg_buffer_size() == 16 * mib
            print("瀏覽器主程序快取 MiB", browser.uc.ctl_get_tcg_buffer_size() // mib)
            for item in shared:
                assert any(candidate is item for candidate, _ in child.host_mappings)
                original = bytes(browser.uc.mem_read(item.base, 1))
                assert child.mprotect(item.base, 4096, 3) == -errno.EACCES
                try:
                    child.uc.mem_write(item.base, bytes([original[0] ^ 255]))
                except OSError as error:
                    assert error.errno == errno.EFAULT
                else:
                    raise AssertionError("不應允許跨程序修改唯讀程式碼")
                assert browser.uc.mem_read(item.base, 1) == original
            child.uc.mem_map(0x60000000, 4096)
            child.uc.mem_write(0x60000000, b"ok")
            assert child.uc.mem_read(0x60000000, 2) == b"ok"
            print("共用唯讀映像位元組", sum(len(image) for image in session.images.values()))
            print("私人檔案快照位元組", sum(len(image) for image in session.images.values()
                                           if isinstance(image, memoryview)))
            assert session.cookie.is_file()
            server.status = 0
            leader.retire(server)
            assert session.cookie is None and leader.processes[session.chrome_pid].status == 0
            assert not session.images and not session.file_images
    finally:
        leader.shutdown()


class BrowserCost:
    """僅在測試端點送出畫面標記時取樣，避免在每次系統呼叫輪詢。"""

    def __init__(self, leader, rounds):
        self.leader = leader
        self.rows = []
        self.stages = [1, 2] * rounds + [3, 4, 5]
        self.previous = {}
        self.retired = {}
        self.epoch = time.monotonic_ns(), time.process_time_ns()
        self.host_write = leader.calls[64]
        self.retire = leader.retire
        leader.calls[64] = self.write
        leader.retire = self.on_retire

    def on_retire(self, process):
        self.retired[process.pid] = process.cpu_ns
        self.retire(process)

    def write(self, fd, pointer, size, *rest):
        if fd != 1 or size != 1:
            return self.host_write(fd, pointer, size, *rest)
        event = self.leader.uc.mem_read(pointer, 1)[0]
        index = len(self.rows)
        if index >= len(self.stages) or event != self.stages[index]:
            raise ValueError("Chrome 畫面順序不符")
        phase = ("啟動" if index == 0 else
                 {1: "按鍵", 2: "點擊", 3: "按鍵", 4: "開啟分頁", 5: "切回分頁"}[event])
        stamp = time.monotonic_ns(), time.process_time_ns()
        elapsed, cpu = (round((end - start) / 1e6, 2) for end, start in zip(stamp, self.epoch))
        self.epoch = stamp
        processes = self.leader.processes
        active = {p.pid: p.cpu_ns for p in processes.values()}
        delta = {pid: value - self.previous.get(pid, 0) for pid, value in (self.retired | active).items()}
        self.retired.clear()
        self.previous = active
        session = next(p.browser_session for p in processes.values() if p.browser_session)
        row = {"階段": phase, "耗時毫秒": elapsed, "宿主CPU毫秒": cpu}
        # Darwin 的 ru_maxrss 以位元組記錄整個宿主程序至今的常駐峰值。
        if sys.platform == "darwin":
            row["常駐峰值MiB"] = round(resource.getrusage(resource.RUSAGE_SELF).ru_maxrss / (1 << 20), 2)
        if index == 0:
            capacities = [p.uc.ctl_get_tcg_buffer_size() // (1 << 20) for p in processes.values()]
            row["快取MiB"] = sorted(capacities)
            assert 32 in capacities, "未觀察到 zygote 衍生的工作程序快取"
        for name, pid in (("測試端點", self.leader.pid), ("顯示服務", session.server_pid),
                          ("瀏覽器主程序", session.chrome_pid)):
            row[name] = round(delta.pop(pid, 0) / 1e6, 2)
        row["子程序"] = round(sum(delta.values()) / 1e6, 2)
        self.rows.append(row)
        print("AOS_COST", json.dumps(row, ensure_ascii=False), flush=True)
        return 1

    def close(self):
        self.leader.calls[64] = self.host_write
        del self.leader.retire


def tabs(profile, rounds, incremental, full_frame):
    probe = profile / "probe"
    subprocess.run(["zig", "cc", "-target", "aarch64-linux-musl", "-static", "-O2", "-Wall",
                    "-Wextra", "-Werror", Path(__file__).with_name("chrome-window-smoke.c"),
                    Path(__file__).resolve().parents[2] / "linux/browser/tiles.c", "-o", probe], check=True)
    home = profile / "Browser/home/browser"
    (home / "index.html").write_text("""<!doctype html><title>AgenticOS</title>
<body style="background:#ee3322"><script>""" + (WEBGL_PROBE if args.gpu_probe else "") + """
document.onclick = () => document.body.style.background = '#06db7a';
document.onkeydown = e => {
    if (e.key === 'a') document.body.style.background = '#7c49e6';
    if (e.key === 'b') window.open('second.html', '_blank');
};
</script>""")
    (home / "second.html").write_text('<!doctype html><title>2</title><body style="background:#db9b42">')
    reader, writer = os.pipe()
    try:
        leader = LinuxProcess(profile, profile, control=reader, width=64, height=64)
        try:
            desktop, endpoint = socket.socketpair()
            with desktop, endpoint:
                desktop.setblocking(False)
                endpoint.setblocking(False)
                leader.descriptors[0] = File("socket", desktop.detach(), device=SocketState(1, 1, 0, False))
                command = ["/probe", "--tabs", str(rounds)]
                if full_frame:
                    command.append("--raw-frame" if full_frame == "raw" else "--full-frame")
                elif incremental:
                    command.append("--incremental")
                leader.load(probe, command)
                server = leader.new_process(next(leader.identifiers), leader.pid)
                leader.processes[server.pid] = server
                server.volumes = ExternalVolumes()
                server.browser_session = browser_session.BrowserSession(server)
                cost = BrowserCost(leader, rounds)
                start = time.monotonic()
                server.browser_session.start(server, endpoint.fileno(), unpack_embedded)
            poll = leader.poll_app_library

            def check_time(services):
                if time.monotonic() - start > 300:
                    raise TimeoutError("Chrome 分頁操作逾時")
                return poll(services)

            leader.poll_app_library = check_time
            try:
                result = leader.run()
                assert result == 0 and len(cost.rows) == len(cost.stages), result
            finally:
                cost.close()
                leader.poll_app_library = poll
            print(f"Chrome 完整視窗、點擊、按鍵、開啟第二頁及切回第一頁通過，共 {time.monotonic() - start:.2f} 秒")
        finally:
            leader.shutdown()
    finally:
        os.close(reader)
        os.close(writer)


browser_session.ARCHIVE = args.archive.resolve(strict=True)
with tempfile.TemporaryDirectory() as temp:
    profile = Path(temp).resolve()
    if args.shared_runtime:
        from unittest.mock import patch
        from uuid import uuid4
        source = profile / str(uuid4())
        source.mkdir()
        check(source)
        (source / "Browser/home/browser/Profile/first-only").write_bytes(b"private")
        profile = profile / str(uuid4())
        profile.mkdir()
    (profile / "Browser").symlink_to(profile)
    try:
        browser_session.install(profile, unpack_embedded)
    except ValueError:
        pass
    else:
        raise AssertionError("不可跟隨瀏覽器根目錄連結")
    (profile / "Browser").unlink()
    if args.shared_runtime:
        with patch("runtime_archive.open_tar", side_effect=AssertionError("第二套執行環境不應重新解包")):
            check(profile)
        assert not (profile / "Browser/home/browser/Profile/first-only").exists()
        print("已在獨立的第二套環境啟動共享區塊的瀏覽器及 Mesa，偏好設定未共用")
    else:
        check(profile)
    marker = profile / "Browser/home/browser/Profile/check"
    marker.write_bytes(b"test")
    check(profile)
    assert marker.read_bytes() == b"test"
    print("兩次啟動、私有連線、關閉及資料保留通過")
    if args.tabs:
        original_load = LinuxProcess.load
        if args.gpu_probe:
            LinuxProcess.load = graphics_load
        try:
            tabs(profile, args.rounds, args.incremental, args.full_frame)
        finally:
            LinuxProcess.load = original_load
