"""驗證 Apple 相容層的 seccomp 規則、執行緒同步及真實 ARM64 系統呼叫。"""
import errno
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from linuxarm64 import LinuxProcess, Thread, PAGE
from linux_seccomp import ALLOW, ERRNO, TRAP, KILL_PROCESS, DecisionCache, decide, validate


def check(guest):
    page = guest.mmap(0, PAGE, 3, 0x22, -1, 0)
    def install(rules, flags=0):
        guest.put(page, "<H6xQ", len(rules), page + 16)
        guest.uc.mem_write(page + 16, b"".join(struct.pack("<HBBI", *item) for item in rules))
        return guest.invoke(guest.calls[277], 1, flags, page)

    allow = (6, 0, 0, ALLOW)
    deny = (6, 0, 0, ERRNO | 1)
    for invalid in ((0x20, 0, 0, 64), (0x20, 0, 0, 1), (0x15, 1, 0, 0),
                    (5, 0, 0, 0xffffffff), (6, 0, 0, 0x7ff00000), (0xff, 0, 0, 0)):
        assert install([invalid, allow]) == -errno.EINVAL
    assert not guest.thread.filters
    assert guest.invoke(guest.calls[277], 1, 0, 0) == -errno.EFAULT
    assert install([allow], 2) == -errno.EINVAL
    assert not validate([(0x20, 0, 0, 0)])
    high = ((0x20, 0, 0, 60), (0x54, 0, 0, 255), (0x15, 0, 1, 42), deny, allow)
    assert validate(high) and decide((high,), 56, 0, [0]*5 + [42 << 32]) == ERRNO | 1
    cache = DecisionCache()
    pc_rule = ((0x20, 0, 0, 8), (0x15, 0, 1, 123), deny, allow)
    for program in (high, pc_rule):
        chain = (program, (allow,))
        for pc, arg, expected in [(123, 42, ERRNO | 1), (5, 0, ALLOW)] * 2:
            assert cache.lookup(chain, 56) is None
            assert decide(chain, 56, pc, [0]*5 + [arg << 32]) == expected
    reads = []
    def read_pc():
        reads.append(123)
        return 123
    assert decide((high,), 56, read_pc, [0]*6) == ALLOW and not reads
    assert decide((pc_rule,), 56, read_pc, [0]*6) == ERRNO | 1 and reads == [123]
    for action in [ALLOW, ERRNO | 3, ERRNO | 7, TRAP | 37, KILL_PROCESS, ALLOW]:
        chain = ((allow,), ((6, 0, 0, action),))
        for _ in range(3):
            assert cache.lookup(chain, 113) == decide(chain, 113, 55, [0]*6) == action
    assert cache.lookup(chain, 512) is None and cache.lookup(chain, 1 << 32) is None
    assert len(cache.results) == 1
    if guest.native_clocks:
        for nr in (113, 169):
            assert install([(0x20, 0, 0, 0), (0x15, 0, 1, nr), deny, allow]) == -errno.EINVAL
        assert install(high) == -errno.EINVAL
    peer = Thread(50)
    guest.threads.append(peer)
    assert install([allow], 1) == 0
    assert peer.filters is guest.thread.filters
    assert install([allow]) == 0
    saved = guest.thread
    guest.thread = peer
    assert install([allow]) == 0
    guest.thread = saved
    before = saved.filters, peer.filters
    assert install([allow], 1) == peer.tid
    assert saved.filters is before[0] and peer.filters is before[1]
    guest.threads.remove(peer)


def check_child_clocks(parent):
    # 相同的系統呼叫依時鐘編號分流，重新執行後也不得繞過限制。
    child = parent.new_process(51, parent.pid)
    try:
        assert not child.native_clocks
        page = child.mmap(0, PAGE, 3, 0x22, -1, 0)
        rules = [(0x20, 0, 0, 0), (0x15, 0, 3, 113), (0x20, 0, 0, 16),
                 (0x15, 0, 1, 1), (6, 0, 0, ERRNO | errno.EPERM), (6, 0, 0, ALLOW)]
        child.put(page, "<H6xQ", len(rules), page + 16)
        child.uc.mem_write(page + 16, b"".join(struct.pack("<HBBI", *rule) for rule in rules))
        assert child.seccomp(1, 0, page) == 0
        successor = child.new_process(child.pid, parent.pid)
        try:
            assert not successor.native_clocks
            filters = successor.thread.filters
            assert decide(filters, 113, 0, [1] * 6) == ERRNO | errno.EPERM
            assert decide(filters, 113, 0, [0] * 6) == ALLOW
            assert decide(filters, 169, 0, [1] * 6) == ALLOW
        finally:
            successor.close_process()
    finally:
        child.close_process()


with tempfile.TemporaryDirectory() as work:
    profile = Path(work)
    root = profile / "root"
    (root / "tmp").mkdir(parents=True)
    source = Path(__file__).with_suffix(".c")
    elf = root / "seccomp-smoke"
    subprocess.run(["zig", "cc", "-target", "aarch64-linux-musl", "-O2", "-static",
                    "-Wall", "-Wextra", "-Werror", source, "-o", elf], check=True)
    reader, writer = os.pipe()
    try:
        for mode in ("rules", "elf"):
            guest = LinuxProcess(root, profile, control=reader, width=64, height=64)
            try:
                if mode == "rules":
                    check_child_clocks(guest)
                    check(guest)
                    print("規則、同步與限制繼承測試通過，原生時鐘啟用狀態", guest.native_clocks)
                else:
                    guest.load(elf, ["/seccomp-smoke"], ["LANG=C"], "/seccomp-smoke")
                    result = guest.run()
                    assert result == 0, result
                    assert not (root / "tmp/denied").exists()
            finally:
                guest.shutdown()
    finally:
        os.close(reader)
        os.close(writer)
