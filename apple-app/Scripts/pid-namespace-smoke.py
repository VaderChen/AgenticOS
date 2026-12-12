"""在 Apple 相容層中驗證ARM64 程序的 PID 隔離、孤兒程序接管與子樹回收。"""
import gc
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import weakref

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from linuxarm64 import LinuxProcess
from user_namespace import NEWUSER
from pid_namespace import NEWPID


def lifecycle(guest):
    init = guest.processes[guest.clone(NEWUSER | NEWPID | 17, 0, 0, 0, 0)]
    parent = guest.processes[init.fork(17, 0)]
    orphan = guest.processes[parent.fork(17, 0)]
    nested = guest.processes[init.clone(NEWPID | 17, 0, 0, 0, 0)]
    sibling = guest.processes[guest.clone(NEWUSER | NEWPID | 17, 0, 0, 0, 0)]
    assert nested.getpid() == init.getpid() == sibling.getpid() == 1
    assert init.visible_pid(sibling.pid) == nested.visible_pid(init.pid) == 0
    assert orphan.getppid() == parent.getpid()
    parent.status = 0
    guest.retire(parent)
    assert orphan.getppid() == 1
    assert (init.pid, parent.pid) in guest.exited_children
    init.status = 0
    guest.retire(init)
    assert nested.status == orphan.status == 137
    assert sibling.status is None and guest.status is None


def release_children(guest):
    # 保留程序物件，驗證即使尚未進行循環回收也能歸還執行引擎和轉譯快取。
    enabled = gc.isenabled()
    gc.disable()
    try:
        children = [guest.new_process(n, guest.pid) for n in range(50, 55)]
        refs = [weakref.ref(child.uc) for child in children]
        try:
            for child in children:
                assert child.uc.ctl_get_tcg_buffer_size() == 16 * 1024 * 1024
        finally:
            for child in children:
                child.close_process()
        assert all(ref() is None for ref in refs)
    finally:
        if enabled:
            gc.enable()


def main():
    with tempfile.TemporaryDirectory() as folder:
        profile = Path(folder)
        root = profile / "root"
        (root / "tmp").mkdir(parents=True)
        elf = root / "pid-namespace-smoke"
        subprocess.run(["zig", "cc", "-target", "aarch64-linux-musl", "-static", "-O2",
                        "-Wall", "-Wextra", "-Werror", Path(__file__).with_suffix(".c"), "-o", elf], check=True)
        reader, writer = os.pipe()
        try:
            for mode in ("lifecycle", "guest"):
                guest = LinuxProcess(root, profile, width=64, height=64, control=reader)
                try:
                    if mode == "lifecycle":
                        release_children(guest)
                        lifecycle(guest)
                    else:
                        guest.load(elf, ["/pid-namespace-smoke"], ["LANG=C"], "/pid-namespace-smoke")
                        status = guest.run()
                        assert status == 0, status
                finally:
                    guest.shutdown()
        finally:
            os.close(reader)
            os.close(writer)


if __name__ == "__main__":
    main()
