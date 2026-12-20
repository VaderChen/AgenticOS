"""Apple 客體的單帳號使用者命名空間。所有層皆以相同的非特權宿主身分執行。"""

from __future__ import annotations

import errno
import os
import re
from dataclasses import dataclass, field
from itertools import count

_inodes = count(0xe0000000)

NEWUSER = 0x10000000
OVERFLOW = 65534
MAP_NAMES = ("uid_map", "gid_map", "setgroups")


@dataclass(eq=False)
class UserNamespace:
    depth: int = 0
    parent_uid: int = 1000
    parent_gid: int = 1000
    uid: int | None = 1000
    gid: int | None = 1000
    deny_groups: bool = False
    inode: int = field(default_factory=_inodes.__next__, init=False)

    def child(self):
        if self.uid is None or self.gid is None:
            raise OSError(errno.EPERM, "父層尚未對應身分")
        if self.depth >= 32:
            raise OSError(errno.ENOSPC, "使用者命名空間層數已達上限")
        return UserNamespace(self.depth + 1, self.uid, self.gid, None, None, self.deny_groups)

    def content(self, name):
        if name == "setgroups":
            return b"deny\n" if self.deny_groups else b"allow\n"
        if not self.depth:
            return b"         0          0 4294967295\n"
        inner, outer = (self.uid, self.parent_uid) if name == "uid_map" else (self.gid, self.parent_gid)
        return b"" if inner is None else f"{inner:10d} {outer:10d} {1:10d}\n".encode()

    def update(self, name, data):
        if not self.depth:
            return -errno.EPERM
        if name == "setgroups":
            if self.gid is not None or data.rstrip() != b"deny":
                return -errno.EPERM
            self.deny_groups = True
            return len(data)
        group = name == "gid_map"
        if (self.gid if group else self.uid) is not None or (group and not self.deny_groups):
            return -errno.EPERM
        match = re.fullmatch(rb"[ \t]*([0-9]{1,10})[ \t]+([0-9]{1,10})[ \t]+1[ \t]*\n?", data)
        if not match:
            return -errno.EINVAL
        inner, outer = map(int, match.groups())
        if inner >= 0xffffffff or outer != (self.parent_gid if group else self.parent_uid):
            return -errno.EPERM
        if group:
            self.gid = inner
        else:
            self.uid = inner
        return len(data)


@dataclass(frozen=True)
class MapFile:
    namespace: UserNamespace
    name: str
    access: int = os.O_RDONLY

    def write(self, caller, offset, data):
        if self.access == os.O_RDONLY:
            return -errno.EBADF
        if caller is not self.namespace:
            return -errno.EPERM
        if offset or len(data) >= 4096:
            return -errno.EINVAL
        return caller.update(self.name, data)
