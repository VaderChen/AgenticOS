"""ARM64 Linux 事件集合，交由原有的 Darwin 排程器等候。"""
from collections import OrderedDict
from dataclasses import dataclass
import errno
import select
import struct

EVENT = struct.Struct("<I4xQ")
ONESHOT = 1 << 30
EDGE = 1 << 31
READ_WRITE = 1 | 2 | 4 | 0x2000


@dataclass
class Watch:
    copies: dict
    mask: int
    data: int
    enabled: bool = True
    queue: object = None
    source: int = -1
    pending: int = 0

    def attach(self, file):
        # EV_CLEAR 可保留兩次等待之間「讀空後再寫入」的邊緣。監看本身不持有客體端點。
        queue = select.kqueue()
        flags = select.KQ_EV_ADD | select.KQ_EV_CLEAR
        changes = []
        if self.mask & (1 | 0x2000) or not self.mask & 4:
            changes.append(select.kevent(file.host, filter=select.KQ_FILTER_READ, flags=flags))
        if self.mask & 4:
            changes.append(select.kevent(file.host, filter=select.KQ_FILTER_WRITE, flags=flags))
        queue.control(changes, 0, 0)
        self.queue = queue
        self.source = file.host

    def collect(self):
        for event in self.queue.control([], 2, 0):
            read = event.filter == select.KQ_FILTER_READ
            self.pending |= self.mask & (1 if read else 4)
            if event.flags & select.KQ_EV_EOF:
                self.pending |= 16 | (self.mask & 0x2000 if read else 0)
            if event.flags & select.KQ_EV_ERROR:
                self.pending |= 8


class EventPoll:
    def __init__(self):
        self.watches = OrderedDict()

    def control(self, operation, number, file, event):
        # 登記鍵同時包含 fd 和開啟物件。原 fd 關閉後，dup 或 fork 的副本仍可喚醒。
        key = number, id(file.live_copies())
        if operation == 1 and key in self.watches:
            return -errno.EEXIST
        if operation in (2, 3) and key not in self.watches:
            return -errno.ENOENT
        if operation == 2:
            del self.watches[key]
            return 0
        mask, data = event
        if mask & ~(READ_WRITE | 8 | 16 | ONESHOT | EDGE):
            return -95  # Linux EOPNOTSUPP
        watch = Watch(file.live_copies(), mask, data)
        if mask & EDGE:
            if file.host < 0 or mask & 2:
                return -95
            watch.attach(file)
        self.watches[key] = watch
        return 0


class EventWait:
    def __init__(self, poll, array, maximum, guest):
        self.poll = poll
        self.array = array
        self.maximum = maximum
        self.generation = guest.poll_generation
        self.input_generation = guest.desktop_input.generation

    def prepare(self):
        self.slots = {}
        self.files = {}
        self.edges = {}
        for key, watch in list(self.poll.watches.items()):
            if not watch.copies:
                del self.poll.watches[key]
            elif watch.enabled:
                file = next(iter(watch.copies.values()))
                if watch.queue is not None:
                    if watch.source != file.host:
                        watch.attach(file)
                    self.edges[key] = watch
                    continue
                self.files[key] = file
                self.slots[key, watch.mask & READ_WRITE] = (key,)

    def register(self, descriptors):
        for fd, events in self.host.items():
            descriptors[fd] = descriptors.get(fd, 0) | events

    def finish(self, uc, results, data):
        if not results:
            return 0
        selected = results[:self.maximum]
        watches = self.poll.watches
        payload = b"".join(EVENT.pack(flags, watches[key].data) for (key,), flags in selected)
        uc.mem_write(self.array, payload)
        # 交付成功後才停用單次事件，並輪替仍然就緒的項目。
        for (key,), _ in selected:
            watches[key].pending = 0
            if watches[key].mask & ONESHOT:
                watches[key].enabled = False
            watches.move_to_end(key)
        return len(selected)
