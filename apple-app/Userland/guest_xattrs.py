"""只透過已開啟的檔案描述符存取 Linux user.* 屬性，避免暴露宿主專用的中繼資料。"""
import ctypes
import errno
import os

LIMIT = 65536
PREFIX = b"user."

if not hasattr(os, "listxattr"):
    # Apple 的 Python 沒有 os.*xattr。Darwin 在描述符介面另有 position、options。
    libc = ctypes.CDLL(None, use_errno=True)
    libc.flistxattr.argtypes = [ctypes.c_int, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_int]
    libc.fgetxattr.argtypes = libc.fsetxattr.argtypes = [
        ctypes.c_int, ctypes.c_char_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_uint32, ctypes.c_int,
    ]
    libc.fremovexattr.argtypes = [ctypes.c_int, ctypes.c_char_p, ctypes.c_int]
    libc.flistxattr.restype = libc.fgetxattr.restype = ctypes.c_ssize_t

    def checked(result):
        if result < 0:
            number = ctypes.get_errno()
            raise OSError(number, os.strerror(number))
        return result


def names(fd):
    if hasattr(os, "listxattr"):
        keys = map(os.fsencode, os.listxattr(fd))
    else:
        # 一般標籤可一次讀完。只有屬性很多時才配置上限大小的緩衝區。
        buf = ctypes.create_string_buffer(512)
        size = libc.flistxattr(fd, buf, len(buf), 0)
        if size < 0 and ctypes.get_errno() == errno.ERANGE:
            buf = ctypes.create_string_buffer(LIMIT)
            size = libc.flistxattr(fd, buf, len(buf), 0)
        keys = buf[:checked(size)].split(b"\0")
    return b"".join(key + b"\0" for key in keys if key.startswith(PREFIX))


def read(fd, key, size):
    if hasattr(os, "getxattr"):
        return os.getxattr(fd, key)
    buf = ctypes.create_string_buffer(min(size, LIMIT)) if size else None
    count = checked(libc.fgetxattr(fd, key, buf, len(buf) if buf else 0, 0, 0))
    return buf[:count] if buf else count


def write(fd, key, value, flags):
    if hasattr(os, "setxattr"):
        os.setxattr(fd, key, value, flags)
    else:
        # Linux CREATE / REPLACE 為 1 / 2，Darwin 為 2 / 4。
        checked(libc.fsetxattr(fd, key, value, len(value), 0, flags << 1))


def remove(fd, key):
    if hasattr(os, "removexattr"):
        os.removexattr(fd, key)
    else:
        checked(libc.fremovexattr(fd, key, 0))
