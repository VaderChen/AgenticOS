"""單一客體內的 POSIX 位元組範圍鎖。Darwin 的程序鎖無法區別客體 PID。"""
import errno
import os
import stat

END = 1 << 63
FORMAT = "<hh4xqqi4x"


class RecordLocks:
    def __init__(self):
        self.records = {}

    def release(self, pid, fd):
        if not self.records or fd < 0:
            return
        info = os.fstat(fd)
        key = info.st_dev, info.st_ino
        if key in self.records:
            self.store(key, [r for r in self.records[key] if r[2] != pid])

    def store(self, key, records):
        if records:
            self.records[key] = records
        else:
            self.records.pop(key, None)

    def control(self, guest, file, operation, address):
        if file.host < 0:
            return -errno.EBADF
        info = os.fstat(file.host)
        if not stat.S_ISREG(info.st_mode):
            return -errno.EINVAL
        kind, origin, start, length, _ = guest.get(address, FORMAT)
        if kind not in (0, 1, 2) or origin not in (0, 1, 2) or (operation == 5 and kind == 2):
            return -errno.EINVAL
        if origin == 1:
            start += os.lseek(file.host, 0, os.SEEK_CUR)
        elif origin == 2:
            start += info.st_size
        end = start + length if length else END
        if length < 0:
            start, end = end, start
        if start < 0:
            return -errno.EINVAL
        if start >= END or end > END:
            return -75  # Linux EOVERFLOW
        if operation == 6 and kind != 2:
            access = guest.fd_status_flags(file) & os.O_ACCMODE
            if access == (os.O_WRONLY if kind == 0 else os.O_RDONLY):
                return -errno.EBADF
        pid = guest.internal_pid()
        key = info.st_dev, info.st_ino
        remaining = []
        for lo, hi, owner, mode in self.records.get(key, ()):
            if owner != pid or hi <= start or end <= lo:
                if owner != pid and start < hi and lo < end and kind != 2 and (kind or mode):
                    if operation == 6:
                        return -11  # Linux EAGAIN
                    guest.put(address, FORMAT, mode, 0, lo, 0 if hi == END else hi - lo, guest.visible_pid(owner))
                    return 0
                remaining.append((lo, hi, owner, mode))
            else:
                if lo < start:
                    remaining.append((lo, start, pid, mode))
                if end < hi:
                    remaining.append((end, hi, pid, mode))
        if operation == 5:
            guest.put(address, "<h", 2)
            return 0
        if kind != 2:
            remaining.append((start, end, pid, kind))
        self.store(key, sorted(remaining))
        return 0
