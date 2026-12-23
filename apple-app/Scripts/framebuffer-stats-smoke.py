"""驗證 Apple 客體查詢畫格統計時只讀取一次，分段讀取不混入後續畫格。"""
import errno
import json
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from linuxarm64 import LinuxProcess, PAGE


def check(process):
    page = process.mmap(0, 2 * PAGE, 3, 0x22, -1, 0)
    process.uc.mem_write(page, b"/proc/agenticos-framebuffer\0")
    calls = []

    def present(request):
        assert request is None
        calls.append(request)
        return dict(published=84, presented=80, published_1s=14, presented_1s=12,
                    p95_ms=-1.0, longest_ms=350.0, framebuffer_slots=2,
                    framebuffer_row_bytes=256, framebuffer_bytes=16384,
                    framebuffer_active_bytes=8192, framebuffer_expansions=2, framebuffer_trims=2,
                    metal_snapshots=91, cpu_snapshots=0, fifo_depth=1, fifo_peak=2,
                    fifo_presented=5, fifo_waits=3, gpu_samples_1s=13,
                    gpu_p95_us=257, gpu_max_us=330, gpu_failures=2)

    def snapshot():
        fd = process.invoke(process.openat, -100, page, 0, 0)
        assert fd >= 0
        buf = bytearray()
        while True:
            size = process.invoke(process.read, fd, page + PAGE, 17)
            assert 0 <= size <= 17
            if not size:
                break
            buf.extend(process.uc.mem_read(page + PAGE, size))
        assert process.close(fd) == 0
        return json.loads(buf)

    assert not snapshot()["available"]
    process.framebuffer.active.present = present
    process.framebuffer.refresh = 60000
    stats = snapshot()
    assert len(calls) == 1
    assert stats["available"] and stats["refresh_millihertz"] == 60000
    assert (stats["width"], stats["height"]) == (64, 32)
    assert stats["published_1s"] == 14 and stats["presented_1s"] == 12
    assert stats["longest_ms"] == 350
    assert stats["framebuffer_slots"] == 2
    assert stats["framebuffer_bytes"] == 2 * stats["height"] * stats["framebuffer_row_bytes"]
    assert stats["framebuffer_active_bytes"] * 2 == stats["framebuffer_bytes"]
    assert stats["framebuffer_trims"] == stats["framebuffer_expansions"] == 2
    assert stats["metal_snapshots"] == 91 and stats["cpu_snapshots"] == 0
    assert [stats[k] for k in ("fifo_depth", "fifo_peak", "fifo_presented", "fifo_waits")] == [1,2,5,3]
    assert [stats[k] for k in ("gpu_samples_1s", "gpu_p95_us", "gpu_max_us", "gpu_failures")] == [13,257,330,2]
    assert process.invoke(process.openat, -100, page, 1, 0) == -errno.EROFS


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp) / "root"
        root.mkdir()
        guest = LinuxProcess(root, Path(temp), width=64, height=32)
        try:
            check(guest)
        finally:
            guest.shutdown()
    print("畫格統計、分段讀取、無呈現回呼及唯讀限制通過")
