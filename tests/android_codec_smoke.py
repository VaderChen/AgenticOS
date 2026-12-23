#!/usr/bin/env python3
"""用本機產生的壓縮影音測試隔離解碼器，核對通訊協定、時間戳與畫格。"""
import socket
import struct
import subprocess
import sys

def encode(source, codec, fmt):
    return subprocess.check_output([
        "ffmpeg", "-v", "error", "-nostdin", "-f", "lavfi", "-i", source,
        "-c", codec, "-threads", "1", "-f", fmt, "pipe:1",
    ], timeout=12)

def units(index, size='64x48'):
    if index < 2:
        video = f"color=c=red:size={size}:rate=5:duration=0.2"
        if index == 0:
            return [encode(video, "libx264", "h264")]
        ivf = encode(f"testsrc2=size={size}:rate=10:duration=0.6", "libvpx-vp9", "ivf")
        assert ivf.startswith(b"DKIF")
        units = []
        pos = 32
        while pos < len(ivf):
            length = struct.unpack_from("<I", ivf, pos)[0]
            pos += 12
            assert 0 < length <= len(ivf)-pos
            units.append(ivf[pos:pos+length])
            pos += length
        assert len(units) == 6
        return units
    tone = "sine=frequency=640:sample_rate=48000:duration=0.12"
    if index == 2:
        adts = encode(tone, "aac", "adts")
        parts = []
        while adts:
            n = int.from_bytes(adts[3:6], "big") >> 5 & 8191
            assert 7 < n <= len(adts)
            parts.append(adts[:n])
            adts = adts[n:]
        return parts
    ogg = encode(tone, "libopus", "ogg")
    parts = []
    while ogg:
        assert ogg[:4] == b"OggS"
        table = ogg[27:27+ogg[26]]
        ogg = ogg[27+len(table):]
        partial = b""
        for n in table:
            partial += ogg[:n]
            ogg = ogg[n:]
            if n < 255:
                parts.append(partial)
                partial = b""
        assert not partial
    return parts[2:]

def verify(program, index, packets, hardware=False):
    options = ["--video-accel"] if hardware else []
    w, h = (640, 360) if hardware else (64, 48)
    parent, child = socket.socketpair()
    parent.settimeout(4)
    with parent, child, subprocess.Popen([program, *options], stdin=child, stdout=subprocess.DEVNULL,
                                        stderr=subprocess.DEVNULL, env={}) as proc:
        child.close()
        def read(n):
            data = bytearray()
            while len(data) < n:
                block = parent.recv(n - len(data))
                if not block:
                    raise AssertionError(f"解碼器提前結束，狀態碼 {proc.wait(timeout=1)}")
                data.extend(block)
            return bytes(data)
        try:
            version, mask = struct.unpack("<II", read(8))
            assert version == 0x31434441 and mask & (1 << index)
            if hardware:
                assert mask & (1 << (8 + index)), f"沒有支援格式 {index} 的硬體解碼器"
            else:
                assert mask < 16
            a, b = (w,h) if index < 2 else (48000,1)
            parent.sendall(struct.pack("<4I", index, a, b, 0))
            assert read(24) == bytes(24)
            frames = []
            for i, packet in enumerate(packets + [b""]):
                parent.sendall(struct.pack("<IIq", 1 if packet else 2, len(packet), 12345+i*20000)+packet)
                while True:
                    tag, a, b, time, size = struct.unpack("<IIIqI", read(24))
                    if not tag:
                        break
                    assert 0 < size <= 16 << 20
                    data = read(size)
                    if index < 2:
                        assert (tag, a, b, size) == (3 if hardware else 1, w, h, w*h*4)
                        assert data[3] == 255
                        if index == 0:
                            assert data[0] > 240 and data[1] < 12 and data[2] < 12
                    else:
                        assert (tag, a, b) == (2, 48000, 1) and size % 2 == 0
                    frames.append((time, data))
            assert len(frames) == len(packets) and frames[0][0] == 12345
            assert any(any(data) for _, data in frames)
            if index == 1:
                assert len({data for _, data in frames}) > 1
                assert [time for time, _ in frames] == [12345+i*20000 for i in range(len(packets))]
            parent.sendall(struct.pack("<4I", 3, 0, 0, 0))
            assert read(24) == bytes(24)
            parent.shutdown(socket.SHUT_WR)
            assert proc.wait(timeout=2) == 0
            return len(frames)
        finally:
            if proc.poll() is None:
                proc.kill()

if __name__ == "__main__":
    for index, name in enumerate(["AVC", "VP9", "AAC", "Opus"]):
        print(name, "通過", verify(sys.argv[1], index, units(index)), "個畫格")
        if index < 2 and "--require-hardware" in sys.argv[2:]:
            count=verify(sys.argv[1], index, units(index,"640x360"), hardware=True)
            print(name, "硬體解碼通過", count, "個畫格")
