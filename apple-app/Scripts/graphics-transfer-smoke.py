"""核對圖形工作程序的共享緩衝區在重複送件、解除映射和重新映射時的生命週期。"""
import ctypes
import gc
import mmap
import struct
import sys
import weakref
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from graphics_service import FRAME_REQUEST, GraphicsSocket, GraphicsTransfer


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
    exercise(allocate)
    exercise(lambda _size: None)
    exercise(None)
    print("共享配置、配置失敗回退、一般映射、重複送件與解除後重建均通過。")
