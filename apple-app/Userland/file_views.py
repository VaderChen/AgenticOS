"""讓客體檔案寫入同步更新 MAP_SHARED 唯讀檢視，避免宿主截短檔案造成 SIGBUS。"""
import os
import stat
from weakref import ref


class FileViews:
    def __init__(self):
        self.groups = {}

    def track(self, info, offset, memory):
        key = info.st_dev, info.st_ino
        group = self.groups.setdefault(key, {})
        token = id(memory)

        def remove(_):
            del group[token]
            if not group:
                del self.groups[key]

        # 壽命跟隨最後一個映射，包括 fork 的副本與部分解除映射後留下的區段。
        group[token] = offset, ref(memory, remove)

    def find(self, fd):
        if self.groups and fd >= 0:
            info = os.fstat(fd)
            if stat.S_ISREG(info.st_mode):
                return self.groups.get((info.st_dev, info.st_ino))

    def written(self, fd, buffers, count, offset=None):
        group = self.find(fd) if count else None
        if not group:
            return count
        if offset is None:
            offset = os.lseek(fd, 0, os.SEEK_CUR) - count
        remaining = count
        for data in buffers:
            size = min(remaining, len(data))
            for base, weak in group.values():
                memory = weak()
                left = max(base, offset)
                right = min(base + len(memory), offset + size)
                if left < right:
                    memory[left-base:right-base] = data[left-offset:right-offset]
            remaining -= size
            if not remaining:
                break
            offset += size
        return count

    def truncated(self, fd, size):
        group = self.find(fd)
        if group:
            for base, weak in group.values():
                memory = weak()
                start = max(0, size - base)
                # 只清除截斷的部分，限制暫存記憶體用量。
                if start < len(memory):
                    zeros = bytes(min(65536, len(memory) - start))
                    for index in range(start, len(memory), len(zeros)):
                        stop = min(index + len(zeros), len(memory))
                        memory[index:stop] = zeros[:stop-index]
