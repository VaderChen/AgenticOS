"""核對 AArch64 Linux statx 的四個時間欄位、有效遮罩及缺少建立時間的虛擬節點。"""
import os
import struct
import sys
import tempfile
from pathlib import Path
from types import SimpleNamespace

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
import linuxarm64 as runtime


def packet(info, mask=0x800):
    result = {}
    guest = SimpleNamespace(
        uc=SimpleNamespace(mem_write=result.__setitem__),
        path_stat=lambda fd, name, flags: info,
        stat_time=runtime.LinuxProcess.stat_time,
        stat_owner=lambda item: (1000, 1000),
    )
    assert runtime.LinuxProcess.statx(guest, 5, 10, 0x1000, mask, 24) == 0
    data = result[24]
    assert len(data) == 256
    for offset, name in [(64, "st_atime"), (96, "st_ctime"), (112, "st_mtime")]:
        assert struct.unpack_from("<qI", data, offset) == guest.stat_time(info, name)
    assert data[92:96] == bytes(4)
    return struct.unpack_from("<I", data)[0], struct.unpack_from("<qI", data, 80)


def fixture(**birth):
    return SimpleNamespace(st_mode=0o100600, st_ino=3, st_size=45, st_nlink=1,
                           st_atime=33, st_mtime=44, st_ctime=55, **birth)


assert packet(fixture()) == (0x7ff, (0, 0))
assert packet(fixture(st_birthtime=1.5), 0x7ff) == (0x7ff, (0, 0))
assert packet(fixture(st_birthtime=0)) == (0xfff, (0, 0))
assert packet(fixture(st_birthtime=-0.125)) == (0xfff, (-1, 875000000))
assert packet(fixture(st_birthtime=999.0, st_birthtime_ns=12345678901)) == (0xfff, (12, 345678901))
with tempfile.TemporaryFile() as handle:
    info = os.fstat(handle.fileno())
    mask, (seconds, nanos) = packet(info)
    if getattr(info, "st_birthtime", None) is not None:
        assert mask == 0xfff and abs(seconds + nanos / 1e9 - info.st_birthtime) < 1e-6
    else:
        assert mask == 0x7ff and seconds == nanos == 0
print("建立時間、奈秒優先、舊版浮點秒、負時間、虛擬節點缺值及其他時間欄位通過")
