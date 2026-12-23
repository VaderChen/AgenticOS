#!/usr/bin/python3 -I
"""從 QMP 讀取客體統計。記憶體逐步借出，壓力上升或資料失效就歸還。"""
import json
import os
import socket
import sys
import time


MIB = 1024 * 1024
DEVICE = '/machine/peripheral/aosballoon'


class Budget:
    def __init__(self, maximum, start):
        self.maximum = self.target = maximum
        self.floor = max(1536, maximum - 512)
        # 首次啟動和 dex 載入中間偶有短暫低負載。保留啟動餘裕。
        self.next_change = start + 80
        self.timestamp = 0
        self.received = start
        self.last = {}
        self.quiet = 0
        self.spare = 0
        self.stable = 0
        self.swap_in = self.stalls = 0

    def restore(self, now, reason):
        self.quiet = self.spare = self.stable = 0
        self.next_change = max(self.next_change, now + 20)
        self.target = self.maximum
        return reason

    def update(self, now, sample, actual):
        stamp = sample.get('last-update', 0)
        if not stamp or stamp == self.timestamp:
            self.stable = 0
            if now - self.received >= 7:
                return self.restore(now, 'stale')
            return 'waiting'
        self.received, self.timestamp = now, stamp
        stats = sample.get('stats', {})
        available = stats.get('stat-available-memory', -1)
        if not 0 <= available <= self.maximum * MIB or not self.floor <= actual <= self.maximum:
            return self.restore(now, 'invalid')
        # 有些核心會用無號的 -1 回報未提供的欄位。只比較有效且遞增的計數器。
        def delta(key):
            a, b = self.last.get(key, -1), stats.get(key, -1)
            return b-a if 0 <= a <= b < 2**63 else 0

        self.swap_in = swap = delta('stat-swap-in')
        previous_stalls = self.stalls
        self.stalls = stalls = delta('stat-alloc-stalls')
        oom = delta('stat-oom-kills')
        self.last = stats
        if (available < 384*MIB or oom or swap >= 16*MIB or stalls >= 32
                or (stalls >= 5 and previous_stalls >= 5)):
            return self.restore(now, 'pressure')
        if actual > self.target + 8:
            return self.restore(now, 'deflate')
        if available < 576*MIB or swap >= 4*MIB or stalls or abs(self.target - actual) > 8:
            self.quiet = self.spare = self.stable = 0
            return 'busy'
        self.quiet += 1
        # 可用量包含能回收的快取。大步回收另外要求足夠的空閒頁，避免觸發直接回收。
        free = stats.get('stat-free-memory', -1)
        roomy = 96*MIB <= free <= available and available >= 704*MIB and swap < MIB
        self.spare = self.spare + 1 if roomy else 0
        # 活躍遊戲的空閒頁常低於 96 MiB。兩次小步回收均已生效且三筆
        # 取樣都沒有明顯換入時，在原間隔內多回收 16 MiB，保留快取餘裕。
        stable = (actual == self.target <= self.maximum - 64 and
                  48*MIB <= free <= available and available >= 704*MIB and swap < MIB//2)
        self.stable = self.stable + 1 if stable else 0
        if self.quiet >= 3 and now >= self.next_change and self.target > self.floor:
            # 先小幅回收。客體已交還頁面且連續三次仍很寬裕時，才擴大下一步。
            step = 64 if self.target < self.maximum and self.spare >= 3 else 48 if self.stable >= 3 else 32
            self.target = max(self.floor, self.target - step)
            self.next_change = now + 6
            self.quiet = self.spare = self.stable = 0
            return 'reclaim'
        return 'hold'


def control(connection, maximum):
    connection.settimeout(15)
    stream = connection.makefile('rb')

    def receive():
        line = stream.readline(65536)
        if not line:
            raise EOFError
        return json.loads(line)

    def command(op, **args):
        data = json.dumps(dict(execute=op, arguments=args)).encode() + b'\n'
        connection.sendall(data)
        while True:
            obj = receive()
            if 'event' not in obj:
                return obj.get('return')

    if 'QMP' not in receive() or command('qmp_capabilities') is None:
        return
    trace = os.getenv('AGENTICOS_BALLOON_TRACE') == '1'
    start = time.monotonic()
    budget = Budget(maximum, start)
    previous = maximum
    observed = None
    try:
        while True:
            state = command('query-balloon') or {}
            actual = state.get('actual', 0) // MIB
            sample = command('qom-get', path=DEVICE, property='guest-stats') or {}
            reason = budget.update(time.monotonic(), sample, actual)
            if previous != budget.target:
                if command('balloon', value=budget.target * MIB) is None:
                    raise RuntimeError('balloon')
            if previous != budget.target or trace or actual != observed:
                stats = sample.get('stats', {})
                available = stats.get('stat-available-memory', -1) // MIB
                if not 0 <= available <= maximum:
                    available = -1
                free = stats.get('stat-free-memory', -1) // MIB
                if not 0 <= free <= maximum:
                    free = -1
                print(f'AOS_RAM actual={actual} target={budget.target} available={available} reason={reason} '
                      f'free={free} swapin_kib={budget.swap_in//1024} '
                      f'stalls={budget.stalls} t={int(time.monotonic()-start)}',
                      flush=True)
            observed = actual
            previous = budget.target
            time.sleep(2)
    finally:
        if previous != maximum:
            command('balloon', value=maximum * MIB)


if __name__ == '__main__':
    try:
        with socket.socket(fileno=0) as control_socket:
            control(control_socket, int(sys.argv[1]))
    except (EOFError, ConnectionError):
        pass
    except (ValueError, OSError, RuntimeError) as error:
        print('AOS_RAM stopped=' + type(error).__name__, flush=True)
