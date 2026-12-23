"""Mac 隨附的 Linux 資源。僅讀 App 自帶的解壓庫，直接將資料流交給 tar。"""
from contextlib import contextmanager
import ctypes as c
import io
from pathlib import Path
import tarfile

LIBRARY = Path(__file__).with_name("extractor") / "libzstd.1.dylib"
BLOCK = 64 * 1024
WINDOW_LOG = 19  # 解碼滑動視窗上限 512 KiB，與封裝程序一致。


class Buffer(c.Structure):
    # libzstd 的 ZSTD_inBuffer 與 ZSTD_outBuffer 共用三個欄位的配置。
    _fields_ = [("data", c.c_void_p), ("size", c.c_size_t), ("pos", c.c_size_t)]


def bind(lib, name, *arguments, result=c.c_size_t):
    function = getattr(lib, "ZSTD_" + name)
    function.argtypes = arguments
    function.restype = result
    return function


class ZstdReader(io.RawIOBase):
    """只接受一個完整的標準 Zstandard frame，不接受截斷或尾隨資料。"""

    def __init__(self, source, library):
        super().__init__()
        self.source = source
        self.done = False
        self.storage = c.create_string_buffer(BLOCK)
        self.input = Buffer(c.addressof(self.storage), 0, 0)
        size = c.POINTER(Buffer)
        self.failed = bind(library, "isError", c.c_size_t, result=c.c_uint)
        self.decode = bind(library, "decompressStream", c.c_void_p, size, size)
        self.release = bind(library, "freeDStream", c.c_void_p)
        self.context = bind(library, "createDStream", result=c.c_void_p)()
        if not self.context:
            raise MemoryError("無法配置解壓縮緩衝區")
        try:
            # zstd.h 的 ZSTD_d_windowLogMax。先限制用量再交付任何輸入。
            configure = bind(library, "DCtx_setParameter", c.c_void_p, c.c_int, c.c_int)
            if self.failed(configure(self.context, 100, WINDOW_LOG)):
                raise ValueError("無法設定解壓縮視窗")
        except BaseException:
            self.close()
            raise

    def readable(self):
        return True

    def readinto(self, dest):
        if self.closed:
            raise ValueError("資料流已關閉")
        if self.done or not len(dest):
            return 0
        address = c.addressof(c.c_char.from_buffer(dest))
        output = Buffer(address, len(dest), 0)
        block = self.input
        while not output.pos:
            if block.pos == block.size:
                block.size = self.source.readinto(self.storage)
                block.pos = 0
            previous = block.pos
            remaining = self.decode(self.context, c.byref(output), c.byref(block))
            if self.failed(remaining):
                raise ValueError("Zstandard 資源解壓縮失敗")
            if not remaining:
                if block.pos != block.size or self.source.read(1):
                    raise ValueError("壓縮資源含額外資料")
                self.done = True
                break
            if block.pos == previous and not output.pos:
                raise ValueError("壓縮資源不完整")
        return output.pos

    def close(self):
        if getattr(self, "context", None):
            self.release(self.context)
            self.context = None
        super().close()


@contextmanager
def open_tar(path, *, fileobj=None, gzip_mode="r:gz"):
    path = Path(path)
    if path.suffix != ".zst":
        with tarfile.open(name=path, fileobj=fileobj, mode=gzip_mode) as archive:
            yield archive
        return
    from contextlib import nullcontext
    with (path.open("rb") if fileobj is None else nullcontext(fileobj)) as source:
        with ZstdReader(source, c.CDLL(str(LIBRARY))) as data:
            with tarfile.open(fileobj=data, mode="r|", bufsize=BLOCK) as archive:
                yield archive
            # tar 遇到結尾區塊就停止，仍須讓解碼器核對整個 frame 的尾端。
            scratch = bytearray(BLOCK)
            while data.readinto(scratch):
                pass


def members(archive):
    # 此路徑只接受一般檔案、目錄與符號連結，無須替硬連結保留歷史項目。
    while (entry := archive.next()) is not None:
        archive.members.clear()
        yield entry
