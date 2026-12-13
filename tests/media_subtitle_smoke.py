"""以 35 秒黑底 MKV 驗證內嵌字幕。第一軌預設繁中、第二軌英文，兩者全程顯示不同文字。"""
import hashlib
import os
import select
import struct
import subprocess
import sys
import time

PACKET = struct.Struct("<IIII")
FRAME, STATUS, TRACKS, SUBS = 1, 2, 8, 9
WATCH, SELECT = 22, 24
LIST_SIZE = 8 + 32 * 24
source = os.fsencode(sys.argv[1])
with subprocess.Popen(sys.argv[2:], stdin=subprocess.PIPE, stdout=subprocess.PIPE) as player:
    def send(kind, first, second):
        player.stdin.write(PACKET.pack(kind, first, second, 0))
        player.stdin.flush()

    deadline = time.monotonic() + 45

    def read(size):
        data = bytearray()
        while len(data) < size:
            wait = deadline - time.monotonic()
            assert wait > 0 and select.select([player.stdout], [], [], wait)[0], "等待字幕或畫格逾時"
            block = os.read(player.stdout.fileno(), size - len(data))
            assert block, "播放器提早結束"
            data.extend(block)
        return data

    try:
        player.stdin.write(struct.pack("<I", len(source)) + source)
        send(WATCH, LIST_SIZE, SUBS)
        selected = None
        seen = {}
        sequence = [1, 2, 0, 1]
        step = stable = 0
        previous = None
        while step < len(sequence):
            kind, a, b, c = PACKET.unpack(read(PACKET.size))
            if kind in (TRACKS, SUBS):
                assert a == LIST_SIZE
                data = read(a)
                if kind == TRACKS:
                    continue
                count, selected = struct.unpack_from("<II", data)
                assert count == 2
                rows = [struct.unpack_from("<II16s", data, 8 + 24*i) for i in range(count)]
                assert [row[2].rstrip(b"\0") for row in rows] == [b"chi", b"eng"]
            elif kind == STATUS:
                assert not a & 8, (step, selected, "字幕切換未完成")
            else:
                assert kind == FRAME and (a, b) == (640, 360), kind
                frame = read(a*b*4)
                if selected != sequence[step]:
                    continue
                pixels = frame[0::4]
                digest = hashlib.sha256(pixels).digest()
                stable = stable + 1 if digest == previous else 1
                previous = digest
                if stable < 3:
                    continue
                lit = sum(v > 100 for v in pixels)
                if (lit > 0) != bool(selected) or (selected not in seen and digest in seen.values()):
                    continue
                assert digest == seen.setdefault(selected, digest)
                print(f"字幕軌 {selected}，亮像素 {lit}", flush=True)
                step += 1
                stable = 0
                if step < len(sequence):
                    target = sequence[step]
                    send(SELECT, target, rows[target-1][0] if target else 0)
        player.communicate(timeout=10)
        assert player.returncode == 0
    finally:
        if player.poll() is None:
            player.kill()
