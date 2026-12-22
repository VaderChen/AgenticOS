"""核對圖形工作程序的共享緩衝區在重複送件、解除映射和重新映射時的生命週期。"""
import ctypes
import errno
import gc
import mmap
import struct
import sys
import tempfile
import weakref
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from graphics_service import FRAME_REQUEST, GraphicsSocket, GraphicsTransfer
from linuxarm64 import File, LinuxProcess, PAGE


def check_idle(allocate):
    calls = []

    def discard(buffer):
        calls.append(ctypes.addressof(buffer))
        ctypes.memset(calls[-1], 0, len(buffer))
        return True

    callbacks = (lambda *_: True, None, None, None, allocate) + (None,) * 7 + (discard,)
    with tempfile.TemporaryDirectory() as directory:
        profile = Path(directory)
        root = profile / "root"
        root.mkdir()
        guest = LinuxProcess(root, profile, width=8, height=8, graphics=callbacks)
        try:
            name = guest.mmap(0, PAGE, 3, 0x22, -1, 0)
            guest.uc.mem_write(name, b"agenticos-frame\0")
            fd = guest.memfd_create(name, 1)
            size = 5 * PAGE - 127
            assert fd >= 0 and guest.ftruncate(fd, size) == 0
            base = guest.mmap(0, size, 3, 1, fd, 0)
            assert base > 0
            transfer = guest.graphics_transfer
            address = transfer.address
            socket = GraphicsSocket(transfer, callbacks[0])
            guest.new_fd(File("graphics-client", -1, device=socket))
            assert guest.close(fd) == 0
            guest.uc.mem_write(base, b"x" * size)
            assert guest.madvise(base + 1, size, 9) == -errno.EINVAL
            assert guest.madvise(base, PAGE, 9) == -errno.EOPNOTSUPP
            assert guest.madvise(base + PAGE, size - PAGE, 9) == -errno.EOPNOTSUPP
            guest.graphics_callbacks = callbacks[:-1]
            assert guest.madvise(base, size, 9) == -errno.EOPNOTSUPP
            guest.graphics_callbacks = callbacks
            socket.pending = (7, lambda: 0)
            assert guest.madvise(base, size, 9) == -errno.EBUSY
            socket.collect()
            assert guest.mprotect(base + PAGE, PAGE, 1) == 0
            assert guest.madvise(base, size, 9) == -errno.EACCES
            assert guest.mprotect(base + PAGE, PAGE, 3) == 0
            assert not calls and guest.uc.mem_read(base, size) == b"x" * size
            for _ in range(3):
                assert guest.madvise(base, size, 9) == 0
                assert transfer.address == address and guest.uc.mem_read(base, size) == bytes(size)
                guest.uc.mem_write(base + size - 1, b"x")
                assert ctypes.c_ubyte.from_address(address + size - 1).value == ord("x")
            assert calls == [address] * 3
            # 同位址補回匿名頁後，整段仍可寫，但不再是完整的圖形映射。
            assert guest.mmap(base + PAGE, PAGE, 3, 0x32, -1, 0) == base + PAGE
            assert guest.madvise(base, size, 9) == -errno.EOPNOTSUPP
            assert len(calls) == 3 and guest.uc.mem_read(base + size - 1, 1) == b"x"
            assert guest.munmap(base, size) == 0 and transfer.address == 0
        finally:
            guest.shutdown()


def check_theme_share():
    # 舊版圖形服務和未提供共享圖層的裝置必須保留原有的桌布路徑。
    for upload in (False, True):
        for share in (False, True):
            service = GraphicsSocket(GraphicsTransfer(None), None, wallpaper_upload=upload, wallpaper_share=share)
            service.start(1)
            device = service.replies.popleft()[8:]
            assert device[213] == 0 and device[214] == (0x74 if upload and share else 0)
            assert device[222] == (0x53 if upload and share else 0)
            assert device[224] == (0x75 if upload else 0)


def check_ui_panel():
    extensions = {210: 0x8c, 246: 0xa7, 248: 0x72, 250: 0x57}
    packet = FRAME_REQUEST.pack(23, 0, *([0] * 24))
    panel = SimpleNamespace(active=SimpleNamespace(present=object()))
    for version in (None, extensions, {**extensions,208:0x93}):
        for target in (None, panel):
            for single, multi in (('0','1'),('1','1'),('0','0')):
                calls = []
                transfer = GraphicsTransfer(lambda size: None)
                assert transfer.resize(4096) == 0 and transfer.map(4096)
                def render(*args):
                    calls.append(args[-1])
                    return True

                service = GraphicsSocket(transfer, render, framebuffer=target, extensions=version)
                with patch.dict('os.environ', AGENTICOS_METAL_SINGLE_TILE=single, AGENTICOS_METAL_PANEL_BATCH=multi):
                    service.start(1)
                device = service.replies.popleft()[8:]
                direct = bool(version and target)
                assert device[210] == (0x8c if direct else 0)
                assert device[246] == (0xa7 if version else 0)
                assert device[250] == (0x57 if version else 0)
                assert device[248] == (0 if single == '1' else 0x72 if version else 0x71)
                assert service.send(packet) == len(packet)
                assert service.receive(4, 0) == (4, struct.pack('<I', 0 if direct else 3))
                assert calls == ([panel.active.present] if direct else [])
                calls.clear()
                batched = direct and 208 in version and single=='0' and multi=='1'
                assert device[208] == (0x93 if batched else 0)
                regions = FRAME_REQUEST.pack(24,2,*([0]*24))
                assert service.send(regions) == len(regions)
                assert service.receive(4,0) == (4,struct.pack('<I',0 if batched else 2))
                assert calls == ([panel.active.present] if batched else [])
                transfer.close()


def exercise(allocate):
    transfer = GraphicsTransfer(allocate)
    assert transfer.resize(8192) == 0
    packet = FRAME_REQUEST.pack(1, 0, *([0] * 24))
    uses = []

    def render(_request, handle, size, capacity):
        assert size == 8192 and capacity >= size
        if transfer.buffer is None:
            assert handle == transfer.address
        else:
            assert handle is transfer.buffer
        uses.append(ctypes.c_uint32.from_address(transfer.address).value)
        return True

    socket = GraphicsSocket(transfer, render)
    socket.start(1)
    socket.receive(256, 0)
    for _ in range(3):
        assert transfer.map(transfer.size) and transfer.map(4096) == 0
        assert transfer.resize(4096) == -22
        assert transfer.capacity % mmap.PAGESIZE == 0
        owner = weakref.ref(transfer.buffer) if transfer.buffer is not None else None
        cell = ctypes.c_uint32.from_address(transfer.address)
        assert cell.value == 0
        for value in (17, 91, 27):
            cell.value = value
            assert socket.send(packet) == len(packet)
            assert socket.receive(4, 0) == (4, struct.pack("<I", 0))
        del cell
        transfer.close()
        assert transfer.address == transfer.capacity == 0
        assert socket.send(packet) == -22
        gc.collect()
        assert owner is None or owner() is None
    assert uses == [17, 91, 27] * 3


if __name__ == "__main__":
    def allocate(size):
        storage = ctypes.create_string_buffer(size)
        return storage, ctypes.addressof(storage)

    check_theme_share()
    check_ui_panel()
    check_idle(allocate)
    exercise(allocate)
    exercise(lambda _size: None)
    exercise(None)
    print("面板與批次協商、共享配置、閒置回收、忙碌與分段保護、配置失敗回退、一般映射、重複送件與解除後重建均通過。")
