"""核對大型 ARM64 ELF 的分段讀入、共用頁、權限及錯誤區段。"""
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from elf_image import COPY_CHUNK, HEADER, PAGE, PROGRAM, map_file, map_image


class Memory:
    def __init__(self):
        self.mapped = []
        self.writes = {}

    def mem_map(self, start, length, flags):
        self.mapped.append((start, length, flags))

    def mem_write(self, start, data):
        assert 0 < len(data) <= COPY_CHUNK
        self.writes[start] = data


def headers(entries):
    ident = b"\x7fELF\x02\x01\x01"
    header = HEADER.pack(ident, 3, 183, 1, 0, HEADER.size, 0, 0,
                         HEADER.size, PROGRAM.size, len(entries), 0, 0, 0)
    return header + b"".join(PROGRAM.pack(*entry) for entry in entries)


def main():
    base = 0x10000000
    limit = 0x40000000
    distant = 160 * 1024 * 1024
    data = b"A" * COPY_CHUNK + b"end"
    code = (1, 5, 0, 0, 0, PAGE, PAGE, PAGE)
    writable = (1, 6, distant, PAGE, 0, len(data), len(data) + PAGE, PAGE)
    interpreter = b"/lib/test-loader\0"
    interp = (3, 4, PAGE, 0, 0, len(interpreter), len(interpreter), 1)
    overlap = (1, 4, distant + 1, PAGE + 1, 0, 4, 4, PAGE)
    with tempfile.TemporaryFile() as stream:
        stream.write(headers([code, writable, interp, overlap]))
        stream.seek(PAGE)
        stream.write(interpreter)
        stream.seek(distant)
        stream.write(data)
        stream.flush()
        memory = Memory()
        image = map_file(memory, stream, base, limit)
        assert image.interpreter == interpreter[:-1].decode()
        assert (image.entry, image.phdr, image.phnum) == (base, base + HEADER.size, 4)
        assert memory.writes[base + PAGE] == data[:COPY_CHUNK]
        assert memory.writes[base + PAGE + COPY_CHUNK] == b"end"
        assert memory.writes[base + PAGE + 1] == b"AAAA"
        assert memory.mapped[:2] == [(base, PAGE, 5), (base + PAGE, PAGE, 1)]
        assert memory.mapped[-1] == (base + 2 * PAGE, COPY_CHUNK + PAGE, 3)
        for invalid in (
            (3, 4, 0, 0, 0, distant, distant, 1),
            (1, 5, distant, PAGE, 0, len(data) + 1, len(data) + 1, PAGE),
            (1, 5, distant, limit, 0, 4, 4, PAGE),
        ):
            stream.seek(0)
            stream.write(headers([code, invalid]))
            stream.flush()
            rejected = Memory()
            try:
                map_file(rejected, stream, base, limit)
            except ValueError:
                assert not rejected.mapped
            else:
                raise AssertionError("錯誤區段未被拒絕")
    print("大型 ELF 分段載入、共用頁權限、動態連結器與錯誤區段檢查通過。")


def check_native_memory():
    from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM
    from unicorn.arm64_const import UC_ARM64_REG_X0
    from native_memory import borrow_guest_buffers, copy_image_segment, ram_view

    assert ram_view is not None
    base = 0x10000000
    limit = 0x40000000
    code = (1, 5, 0, 0, 0, PAGE, PAGE, PAGE)
    data = (1, 6, PAGE, 2 * PAGE, 0, PAGE + 13, 2 * PAGE, PAGE)
    shared_page = (1, 4, PAGE + 2, 2 * PAGE + 2, 0, 7, 7, PAGE)
    blob = bytearray(headers([code, data, shared_page]))
    blob.extend(bytes(2 * PAGE + 13 - len(blob)))
    # AArch64 mov x0, #42
    blob[256:260] = bytes.fromhex("400580d2")
    blob[PAGE:] = bytes((i % 251 for i in range(len(blob) - PAGE)))
    image = bytes(blob)
    with tempfile.TemporaryFile() as stream:
        stream.write(image)
        stream.flush()
        for mode in ("參考", "已驗證映像", "檔案"):
            cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
            if mode == "檔案":
                map_file(cpu, stream, base, limit, borrow_guest_buffers)
            else:
                map_image(cpu, image, base, limit, copy_image_segment if mode == "已驗證映像" else None)
            assert list(cpu.mem_regions()) == [(base, base + PAGE - 1, 5),
                                              (base + 2 * PAGE, base + 3 * PAGE - 1, 1),
                                              (base + 3 * PAGE, base + 4 * PAGE - 1, 3)]
            assert bytes(cpu.mem_read(base + 2 * PAGE, 2 * PAGE)) == image[PAGE:] + bytes(PAGE - 13)
            cpu.emu_start(base + 256, base + 260, count=1)
            assert cpu.reg_read(UC_ARM64_REG_X0) == 42

        class ShortRead:
            fileno = stream.fileno
            seek = stream.seek
            read = stream.read

            def readinto(self, view):
                return stream.readinto(view[:-1])

        cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        cpu.mem_map(base - PAGE, PAGE, 1)
        try:
            map_file(cpu, ShortRead(), base, limit, borrow_guest_buffers)
        except ValueError:
            pass
        else:
            raise AssertionError("未拒絕載入途中截短的檔案")
        assert list(cpu.mem_regions()) == [(base - PAGE, base - 1, 1)]
    print("直接映像複製、分段讀入、ARM64 指令執行、BSS、權限與失敗回復通過。")


if __name__ == "__main__":
    main()
    if "--native" in sys.argv[1:]:
        check_native_memory()
