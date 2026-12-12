"""驗證真正的 ARM64 顯示服務、工作階段隔離和重開後的瀏覽器資料。"""
from pathlib import Path
import argparse
import errno
import json
import os
import resource
import subprocess
import select
import socket
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
import browser_session
from linuxarm64 import File, LinuxProcess, unpack_embedded, host_poller, ExternalVolumes, SocketState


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
            assert session.cookie.is_file()
            server.status = 0
            leader.retire(server)
            assert session.cookie is None and leader.processes[session.chrome_pid].status == 0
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


def tabs(profile, rounds):
    probe = profile / "probe"
    subprocess.run(["zig", "cc", "-target", "aarch64-linux-musl", "-static", "-O2", "-Wall",
                    "-Wextra", "-Werror", Path(__file__).with_name("chrome-window-smoke.c"),
                    "-o", probe], check=True)
    home = profile / "Browser/home/browser"
    (home / "index.html").write_text("""<!doctype html><title>AgenticOS</title>
<body style="background:#ee3322"><script>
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
                leader.load(probe, ["/probe", "--tabs", str(rounds)])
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


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("archive", type=Path)
parser.add_argument("--tabs", action="store_true", help="用完整 Chrome 驗證兩個分頁的互動與畫面")
parser.add_argument("--rounds", type=int, default=1, help="完整視窗點擊與按鍵輪數，1 到 30")
args = parser.parse_args()
if not 1 <= args.rounds <= 30 or (not args.tabs and args.rounds != 1):
    parser.error("指定輪數需搭配 --tabs 且介於 1 到 30")
browser_session.ARCHIVE = args.archive.resolve(strict=True)
with tempfile.TemporaryDirectory() as temp:
    profile = Path(temp).resolve()
    (profile / "Browser").symlink_to(profile)
    try:
        browser_session.install(profile, unpack_embedded)
    except ValueError:
        pass
    else:
        raise AssertionError("不可跟隨瀏覽器根目錄連結")
    (profile / "Browser").unlink()
    check(profile)
    marker = profile / "Browser/home/browser/Profile/check"
    marker.write_bytes(b"test")
    check(profile)
    assert marker.read_bytes() == b"test"
    print("兩次啟動、私有連線、關閉及資料保留通過")
    if args.tabs:
        tabs(profile, args.rounds)
