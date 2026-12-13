"""驗證 Linux 播放器完整音訊、背景播放及視覺化。

傳入播放器可見的測試檔絕對路徑、長度（整秒）、ALSA 錄製檔路徑及播放器命令。
測試檔應為連續有聲的 MP3、FLAC 或 MKV，裝置需錄製 48 kHz S16_LE 雙聲道。
可在路徑前加上 --source-info 聲道數 取樣率 路徑代碼，同時驗證來源資訊。
例如在已配置 ALSA 錄製裝置的環境執行
python3 tests/media_linux_pcm_smoke.py /test.flac 12 /tmp/audio.raw /usr/local/libexec/agenticos-media
"""
import argparse
import array
import hashlib
import os
from pathlib import Path
import select
import struct
import subprocess
import sys
import time

PACKET = struct.Struct("<IIII")
FRAME, STATUS, FAILED, SIGNAL, AUDIO_INFO = 1, 2, 3, 4, 7
VOLUME, VISUAL, VISIBLE, ANALYSIS = 18, 19, 20, 21
READY, ENDED, AUDIO_ONLY = 1, 8, 16


def exercise(player, path, seconds, source_info):
    def send(kind, first, second=0, third=0):
        player.stdin.write(PACKET.pack(kind, first, second, third))
        player.stdin.flush()

    deadline = time.monotonic() + seconds * 2 + 60

    def read(size):
        data = bytearray()
        while len(data) < size:
            wait = min(30, deadline - time.monotonic())
            if wait <= 0 or not select.select([player.stdout], [], [], wait)[0]:
                raise TimeoutError("等待播放器封包逾時")
            block = os.read(player.stdout.fileno(), size - len(data))
            if not block:
                raise EOFError("未收到播畢訊息")
            data.extend(block)
        return data

    encoded = os.fsencode(path)
    player.stdin.write(struct.pack("<I", len(encoded)) + encoded)
    info = None
    send(ANALYSIS, 712, 1672, AUDIO_INFO if source_info else 0)
    audio = path.suffix.lower() != ".mkv"
    changes = 0
    last = -1
    seen = set()
    while True:
        kind, first, second, third = PACKET.unpack(read(PACKET.size))
        if kind == STATUS:
            if not first & READY:
                continue
            assert bool(first & AUDIO_ONLY) == audio
            if first & ENDED:
                assert abs(third - seconds * 1000) < 100 and second >= third - 100
                break
            if second // 350 > last:
                last = second // 350
                send(VOLUME, 65 + last % 25)
                send(VISUAL, last % 3)
                send(VISIBLE, int(last % 4 != 0))
                changes += 1
        elif kind == AUDIO_INFO:
            assert source_info
            info = [first, second, third]
        elif kind == FAILED:
            raise RuntimeError("播放器回報錯誤")
        else:
            if audio:
                assert kind == SIGNAL and first in (712, 1672)
                size = first
            else:
                assert kind == FRAME and (first, second) == (640, 360)
                size = first * second * 4
            digest = hashlib.sha256(read(size)).digest()
            if len(seen) < 10:
                seen.add(digest)
    assert info == source_info, (info, source_info)
    assert len(seen) >= 3 and changes >= 3
    return changes


def exercise_recording(command, source, seconds, recording, source_info):
    if not __debug__:
        raise RuntimeError("驗證程式需要啟用 Python 斷言")
    assert not recording.exists(), "請指定新的錄製檔"
    with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as player:
        try:
            changes = exercise(player, source, seconds, source_info)
            player.communicate(timeout=30)
            assert player.returncode == 0
        finally:
            if player.poll() is None:
                player.kill()

    samples = array.array("h", recording.read_bytes())
    if sys.byteorder != "little":
        samples.byteswap()
    frames = len(samples) // 2
    # AAC 封裝可能保留尾端補齊樣本，仍須完整涵蓋原始測試訊號。
    assert seconds * 48000 <= frames <= seconds * 48000 + 4096, frames
    for i in range(1920, len(samples) - 1920, 960):
        for channel in (0, 1):
            assert max(map(abs, samples[i+channel:i+960:2])) >= 20, (i / 96000, channel)
    return frames, changes


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source-info", nargs=3, type=int, metavar=("CHANNELS", "RATE", "ROUTE"))
    parser.add_argument("source", type=Path)
    parser.add_argument("seconds", type=int)
    parser.add_argument("recording", type=Path)
    parser.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    frames, changes = exercise_recording(**vars(args))
    print(f"{args.source} 通過，{frames} 幀，{changes} 組音量、視覺與顯示切換")


if __name__ == "__main__":
    main()
