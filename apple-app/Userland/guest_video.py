"""供 ARM64 客體同步編解碼 HEVC 與 H.264。每個描述元各自保留參考幀。"""
import ctypes as c
import errno


class VideoDevice:
    paths = ("/dev/agenticos-h264", "/dev/agenticos-hevc",
             "/dev/agenticos-encode-h264", "/dev/agenticos-encode-hevc")
    operation = 0x40205601

    def __init__(self, library, path):
        if not library:
            raise OSError(errno.ENODEV, path)
        self.encoding = "-encode-" in path
        try:
            driver = c.CDLL(str(library))
            create = driver.aos_encoder_open if self.encoding else driver.aos_video_open
            create.argtypes = [c.c_int]
            create.restype = c.c_void_p
            self.release = driver.aos_encoder_close if self.encoding else driver.aos_video_close
            self.release.argtypes = [c.c_void_p]
            self.release.restype = None
            self.transfer = driver.aos_video_encode if self.encoding else driver.aos_video_decode
            self.transfer.argtypes = [c.c_void_p, c.c_void_p, c.c_size_t, c.c_int,
                                      c.c_int, c.c_void_p, c.c_size_t, c.c_int]
            self.transfer.restype = c.c_int
        except (OSError, AttributeError) as error:
            raise OSError(errno.ENODEV, path) from error
        self.handle = create(path.endswith("-hevc"))
        if not self.handle:
            raise OSError(errno.ENODEV, path)

    def close(self):
        if self.handle:
            self.release(self.handle)
            self.handle = None

    def process(self, guest, arg, borrow, read, write):
        if not self.handle or not guest.mapped_with_permission(arg, arg + 32, read):
            return -errno.EFAULT
        src, dst, size, width, height, flags = guest.get(arg, "<QQIIII")
        if not (0 < width <= 4096 and 0 < height <= 2160):
            return -errno.EINVAL
        if self.encoding:
            if size != width * height * 3 or flags > 3:
                return -errno.EINVAL
            count = 4194304
        else:
            if not (0 < size <= 4194304 and flags <= 1):
                return -errno.EINVAL
            count = width * height * 4
        if (not guest.mapped_with_permission(src, src + size, read)
                or not guest.mapped_with_permission(dst, dst + count, write)):
            return -errno.EFAULT
        with borrow(guest.uc, [(src, size)], size, read) as inputs, \
                borrow(guest.uc, [(dst, count)], count, write) as outputs:
            data = ((c.c_ubyte * size).from_buffer(inputs[0]) if inputs
                    else bytes(guest.uc.mem_read(src, size)))
            pixels = ((c.c_ubyte * count).from_buffer(outputs[0]) if outputs and not dst % 4
                      else c.create_string_buffer(count))
            result = self.transfer(self.handle, data, size, width, height, pixels, count, flags)
            if result <= 0 or result > count:
                return -errno.EIO
            if not outputs or dst % 4:
                guest.uc.mem_write(dst, pixels[:result if self.encoding else count])
        return result if self.encoding else 0
