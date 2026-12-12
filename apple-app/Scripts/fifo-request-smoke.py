"""以 macOS App 內的 ARM64 相容層核對 FIFO 等待期間的翻頁語意。"""

import argparse
import errno
import mmap
import os
import sys
import tempfile
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app", type=Path)
    args = parser.parse_args()
    sys.path.insert(0, str(args.app.resolve() / "Contents/Resources/Arm64Userland"))
    from linuxarm64 import File, LinuxProcess, SocketWait

    with tempfile.TemporaryDirectory() as folder, open(os.devnull, "rb") as control:
        profile = Path(folder)
        seen = []
        busy = False

        def present(address, overlap, length, offset, stride, fifo, metal_import):
            seen.append(address + offset)
            return control.fileno() if busy else 0

        guest = LinuxProcess(profile, profile, width=256, height=8, present=present, control=control.fileno())
        try:
            fd = guest.new_fd(File("/dev/fb0", -1, device=guest.framebuffer))
            request, pixels = 0x10000, 0x40000
            guest.uc.mem_map(request, 4096)
            guest.map_backing(pixels, 16384, 3, mmap.mmap(-1, 16384), venus_memory=True)

            def enqueue():
                nonlocal busy
                guest.put(request, "<QIIII", pixels, 256, 8, 1024, 0)
                busy = True
                try:
                    guest.ioctl(fd, guest.framebuffer.fifo_present, request)
                except SocketWait as wait:
                    return wait.resume
                finally:
                    busy = False
                raise AssertionError("佇列已滿時應暫停送出")

            resume = enqueue()
            guest.put(request, "<QIIII", pixels + 4096, 256, 8, 1024, 0)
            assert resume() == 0 and seen[-2] == seen[-1]

            resume = enqueue()
            guest.mprotect(pixels, 4096, 0)
            count = len(seen)
            assert resume() == -errno.EFAULT and len(seen) == count
            guest.mprotect(pixels, 4096, 3)

            # 恢復權限後仍可能保留多個區段，同一畫格和跨頁時間值都應可存取。
            resume = enqueue()
            assert resume() == 0
            guest.put_checked(pixels + 4092, "<QQ", 7, 11)
            assert guest.get(pixels + 4092, "<QQ") == (7, 11)

            resume = enqueue()
            guest.munmap(pixels, 16384)
            count = len(seen)
            assert resume() == -errno.EFAULT and len(seen) == count
        finally:
            guest.shutdown()
    print("FIFO 翻頁通過。等待後保留原始畫格描述，並重新驗證像素的權限和映射。")


if __name__ == "__main__":
    main()
