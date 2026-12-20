"""驗證 ARM64 事件通知與客體程序檔案鎖。"""
import os
import select
import struct
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from linuxarm64 import LinuxProcess, PAGE
from unicorn.arm64_const import UC_ARM64_REG_X0


def check_mixed_wait(root, profile):
    guest = LinuxProcess(root, profile, width=64, height=64)
    try:
        page = guest.mmap(0, PAGE, 3, 0x22, -1, 0)
        assert guest.pipe2(page, 0) == 0
        reader, writer = guest.get(page, "<ii")
        host = guest.descriptor(reader).host
        counter = guest.eventfd2(0, 0)
        epfd = guest.epoll_create1(0)
        for fd in (reader, counter):
            guest.put(page, "<I4xQ", 1, fd)
            assert guest.epoll_ctl(epfd, 1, fd, page) == 0
        guest.thread.context = guest.uc.context_save()
        # 只跑排程器。不在這個沒有載入 ELF 的客體內執行指令。
        with patch.object(guest.uc, "emu_start") as resume:
            assert guest.epoll_pwait(epfd, page, 2, -1, 0, 0) == 0
            with patch.object(guest, "poll_ready", wraps=guest.poll_ready) as checks:
                for events in ({}, {guest.descriptor(writer).host: select.POLLOUT}):
                    waiting = {}
                    guest.step(waiting, events, {})
                    assert waiting[host] & select.POLLIN
                checks.assert_not_called()
                resume.assert_not_called()
                guest.descriptor(counter).device.update(guest, 1)
                guest.step({}, {}, {})
                checks.assert_called_once()
                assert guest.uc.reg_read(UC_ARM64_REG_X0) == 1
                assert guest.get(page, "<I4xQ") == (1, counter)
            guest.descriptor(counter).device.update(guest, 0)
            assert guest.epoll_pwait(epfd, page, 2, -1, 0, 0) == 0
            assert os.write(guest.descriptor(writer).host, b"x") == 1
            guest.step({}, {host: select.POLLIN}, {})
            assert guest.uc.reg_read(UC_ARM64_REG_X0) == 1
            assert guest.get(page, "<I4xQ") == (1, reader)
            assert os.read(host, 1) == b"x"
            assert guest.epoll_pwait(epfd, page, 2, 1000, 0, 0) == 0
            guest.thread.runnable_at = 0
            guest.step({}, {}, {})
            assert guest.uc.reg_read(UC_ARM64_REG_X0) == 0
            assert resume.call_count == 3
    finally:
        guest.shutdown()
    print("混合等待略過無關事件，計數器、管線與逾時均能喚醒。")


def check_desktop_pipe(root, profile):
    reader, writer = os.pipe()
    try:
        os.set_blocking(writer, False)
        guest = LinuxProcess(root, profile, width=64, height=64, wire=writer)
        try:
            page = guest.mmap(0, PAGE, 3, 0x22, -1, 0)
            duplicate = guest.dup(1)
            def writable(expected):
                # 同時監看原描述符、副本和負值停用欄。舊的 revents 也要被清掉。
                slots = b"".join(struct.pack("<ihh", fd, select.POLLOUT, -1) for fd in (1, duplicate, -1))
                guest.uc.mem_write(page, slots + bytes(16))
                assert guest.ppoll(page, 3, page + len(slots)) == (2 if expected else 0)
                mask = select.POLLOUT if expected else 0
                assert [guest.get(page + 6 + i * 8, "<h")[0] for i in range(3)] == [mask, mask, 0]

            writable(True)
            filled = 0
            try:
                while True:
                    filled += os.write(writer, bytes(4096))
            except BlockingIOError:
                pass
            writable(False)
            while filled:
                filled -= len(os.read(reader, filled))
            writable(True)
            frame = b"\xa5\x5a^\x0d\x00desktop-ready"
            guest.uc.mem_write(page, frame)
            assert guest.write(duplicate, page, len(frame)) == len(frame)
            assert os.read(reader, len(frame)) == frame
        finally:
            guest.shutdown()
    finally:
        os.close(reader)
        os.close(writer)
    print("桌面輸出管線、重複描述符、塞滿與恢復傳送均通過。")


def main():
    with tempfile.TemporaryDirectory() as folder:
        profile = Path(folder)
        root = profile / "root"
        (root / "tmp").mkdir(parents=True)
        check_desktop_pipe(root, profile)
        check_mixed_wait(root, profile)
        elf = root / "event-poll-smoke"
        subprocess.run(["zig", "cc", "-target", "aarch64-linux-musl", "-static", "-O2",
                        "-Wall", "-Wextra", "-Werror", Path(__file__).with_suffix(".c"), "-o", elf], check=True)
        reader, writer = os.pipe()
        try:
            with (profile / "log").open("w+") as log:
                guest = LinuxProcess(root, profile, width=64, height=64, control=reader, diagnostics=log)
                try:
                    guest.load(elf, ["/event-poll-smoke"], ["LANG=C"], "/event-poll-smoke")
                    status = guest.run()
                    log.seek(0)
                    assert status == 0 and "AOS_ARM64_EPOLL_PASS" in log.read().splitlines(), status
                    print("AOS_ARM64_EPOLL_PASS")
                finally:
                    guest.shutdown()
        finally:
            os.close(reader)
            os.close(writer)


if __name__ == "__main__":
    main()
