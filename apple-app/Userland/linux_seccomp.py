"""ARM64 客體的 seccomp 過濾器。僅接受已實作且可完整驗證的 classic BPF 指令。"""
import errno
import struct

ARCH = 0xc00000b7
KILL_PROCESS, TRAP, ERRNO, ALLOW = 0x80000000, 0x30000, 0x50000, 0x7fff0000
ACTIONS = (KILL_PROCESS, TRAP, ERRNO, ALLOW)  # 由嚴至寬
JUMPS = (0x15, 0x25, 0x35, 0x45)  # JEQ、JGT、JGE、JSET，對象為常數


def validate(program):
    if not program or len(program) > 4096 or program[-1][0] != 6:
        return False
    for index, (op, yes, no, k) in enumerate(program):
        if op == 0x20:  # LD W ABS，seccomp_data 共 64 位元組
            if k >= 64 or k % 4:
                return False
        elif op == 6:  # RET K
            if k & 0xffff0000 not in ACTIONS:
                return False
        elif op == 5 or op in JUMPS:
            if index + 1 + (k if op == 5 else max(yes, no)) >= len(program):
                return False
        elif op not in (0, 0x54, 0x44, 0xa4):  # LD IMM、AND、OR、XOR
            return False
    return True


def evaluate(program, number, pc=None, args=()):
    # 安裝時只提供系統呼叫編號與架構，無法靜態判定的路徑不得直接放行。
    acc = index = 0
    while True:
        op, yes, no, k = program[index]
        index += 1
        if op == 6:
            return k
        if op == 0x20:
            if k == 0:
                acc = number & 0xffffffff
            elif k == 4:
                acc = ARCH
            elif pc is None:
                return None
            else:
                # 只有實際讀取指令位址的規則才需跨入原生引擎讀暫存器。
                if k < 16 and callable(pc):
                    pc = pc()
                value = pc if k < 16 else args[(k - 16) // 8]
                acc = (value >> (32 if k & 4 else 0)) & 0xffffffff
        elif op == 0:
            acc = k
        elif op == 0x54:
            acc &= k
        elif op == 0x44:
            acc |= k
        elif op == 0xa4:
            acc ^= k
        elif op == 5:
            index += k
        else:
            match = (acc == k if op == 0x15 else acc > k if op == 0x25
                     else acc >= k if op == 0x35 else acc & k)
            index += yes if match else no


def decide(filters, number, pc, args):
    result = ALLOW
    for program in reversed(filters):
        value = evaluate(program, number, pc, args)
        if value is None:
            return None
        if ACTIONS.index(value & 0xffff0000) < ACTIONS.index(result & 0xffff0000):
            result = value
            if result & 0xffff0000 == KILL_PROCESS:
                break
    return result


class DecisionCache:
    """僅保存與指令位置及參數無關的判定。各程序獨立持有一條不可變的過濾鏈。"""

    def __init__(self):
        self.chain = None
        self.results = {}

    def lookup(self, filters, number):
        if self.chain is not filters:
            self.chain = filters
            self.results.clear()
        # 限制客體可造成的快取大小。其他編號及動態規則仍交給完整判定。
        if not 0 <= number < 512:
            return None
        if number not in self.results:
            self.results[number] = decide(filters, number, None, ())
        return self.results[number]


def install(guest, operation, flags, address, *_):
    if operation == 2 and not flags:  # SECCOMP_GET_ACTION_AVAIL
        return 0 if guest.get(address, "<I")[0] in ACTIONS else -95
    if operation != 1 or flags not in (0, 1):  # SET_MODE_FILTER，可選 TSYNC
        return -errno.EINVAL
    size, pointer = guest.get(address, "<H6xQ")
    if not 0 < size <= 4096:
        return -errno.EINVAL
    thread = guest.thread
    current = thread.filters
    if size + sum(len(item) + 4 for item in current) > 32768:
        return -errno.ENOMEM
    raw = guest.uc.mem_read(pointer, size * 8)
    program = tuple(struct.iter_unpack("<HBBI", raw))
    if not validate(program):
        return -errno.EINVAL
    # 原生時鐘在進入 Python 之前回傳。只有不受參數、PC 影響且必定放行才可保留。
    if guest.native_clocks and any(evaluate(program, nr) != ALLOW for nr in (113, 169)):
        return -errno.EINVAL
    targets = [thread]
    if flags and not thread.vfork_parent:
        targets = [peer for peer in guest.threads if not peer.vfork_parent]
        for peer in targets:
            if len(peer.filters) > len(current) or any(a is not b for a, b in zip(peer.filters, current)):
                return guest.pid_ns.local(peer.tid)
    # 協作式排程下，同一系統呼叫中先完成全部驗證，再原子發布不可變的過濾鏈。
    updated = current + (program,)
    for peer in targets:
        peer.filters = updated
    return 0
