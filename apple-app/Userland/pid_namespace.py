"""客體程序編號視圖。排程、記憶體與 wait 表始終使用不重用的內部編號。"""
from dataclasses import dataclass, field
from itertools import count

NEWPID = 0x20000000
_inodes = count(0xd0000000)


@dataclass(frozen=True, eq=False)
class PidNamespace:
    init: int = 1
    parent: "PidNamespace | None" = None
    inode: int = field(default_factory=_inodes.__next__, init=False)

    def contains(self, other):
        while other is not None:
            if other is self:
                return True
            other = other.parent
        return False

    def local(self, number):
        # 除 init 外採用稀疏編號。內部 PID 從 2 起算，不會與本層的 1 碰撞。
        return 1 if number == self.init else number

    def resolve(self, number, processes):
        if number <= 0 or (self.parent and number == self.init):
            return None
        process = processes.get(self.init if number == 1 else number)
        if process and self.contains(process.pid_ns):
            return process
        return None

    def translate(self, origin, number):
        return self.local(number) if self.contains(origin) else 0
