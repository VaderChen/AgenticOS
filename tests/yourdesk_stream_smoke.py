"""僅在無外網的 Linux 容器內用合成畫面驗證原生 YourDesk 雙端協商。"""
import os
import secrets
import struct
import subprocess
import sys
import threading
import time

assert os.geteuid() and os.environ.get("AOS_YD_ISOLATED") == "1" and os.path.exists("/.dockerenv")
peer = sys.argv[1]
legacy = len(sys.argv) == 3
secret = secrets.token_hex(12).encode()
host = subprocess.Popen([peer, "--host"], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
encoders = set()
controls = []
patches = []
width, height = 640, 360


def capture():
    try:
        host.stdin.write(secret + b"\0")
        host.stdin.flush()
        count = 0
        while packet := host.stdout.read(8):
            if packet[:1] in (b"K", b"P"):
                controls.append(struct.unpack("<cBHHH", packet)[:4])
            if packet[0] != ord("F"):
                continue
            encoders.add(packet[3])
            caps = 0x8000 if packet[6] == 2 else 0
            if not legacy and packet[1] and packet[3]>=2 and not packet[2] and count in (5,6):
                host.stdin.write(struct.pack("<cBHHH", b"N", 0, width, height, caps))
                host.stdin.flush()
                count+=1
                continue
            if not legacy and packet[1] and packet[3]>=2 and not packet[2] and count and count%10:
                # 更新兩個不同位置，檢查解碼端仍收到完整視訊。
                host.stdin.write(struct.pack("<cBHHH",b"D",2,width,height,caps))
                for x,y in ((0,0),(width-32,height-32)):
                    host.stdin.write(struct.pack("<4H",x,y,32,32))
                    host.stdin.write(bytes([220,count%31,20])*1024)
                host.stdin.flush()
                patches.append(count)
                count+=1
                continue
            host.stdin.write(struct.pack("<cBHHH", b"F", 0, width, height, caps))
            host.stdin.write(bytes([220, count % 31, 20]) * (width * height))
            host.stdin.flush()
            count += 1
    except BrokenPipeError:
        pass


thread = threading.Thread(target=capture, daemon=True)
thread.start()
viewer = None
try:
    time.sleep(1)
    viewer = subprocess.Popen([sys.argv[2] if legacy else peer], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    viewer.stdin.write(b"127.0.0.1:47823".ljust(256, b"\0") + secret.ljust(64, b"\0"))
    viewer.stdin.flush()
    frames = 0
    delivered = []
    target = 15 if legacy else 60
    for _ in range(target * 10):
        packet = viewer.stdout.read(20)
        assert len(packet) == 20, (host.poll(), viewer.poll(), frames, encoders)
        kind, x, flags, w, h = struct.unpack("<5I", packet)
        if kind == 2:
            data = viewer.stdout.read(w * h * 4)
            assert (w, h) == (width, height) and len(data) == w * h * 4
            if frames >= 5:
                delivered.append(time.monotonic())
            assert data[0] < 50 and data[2] > 175 and data[3] == 0, data[:4]
        elif kind == 4:
            if legacy:
                assert not flags & 16
                frames += 1
            elif flags & 16:
                frames += 1
            if frames == 4:
                viewer.stdin.write(struct.pack("<5I", 3, 0, 0, 0, 0))
                if not legacy:
                    for kind, a, b, mask in [
                        (2, 0xffe3, 1, 0), (2, 99, 1, 0), (2, 99, 0, 0), (2, 0xffe3, 0, 0),
                        (1, 0, 0, 1), (1, 639, 359, 1), (1, 639, 359, 0),
                        (1, 7, 9, 4), (1, 7, 9, 0), (1, 317, 123, 8), (1, 317, 123, 0),
                    ]:
                        viewer.stdin.write(struct.pack("<5I", kind, a, b, mask, 0))
                viewer.stdin.flush()
            if frames >= target:
                break
        else:
            assert kind == 1, kind
    assert frames >= target and len(delivered) >= target - 6
    rate = (len(delivered)-1)/(delivered[-1]-delivered[0])
    print(f"暖機後檢視器收到 {len(delivered)} 幀，平均 {rate:.2f} FPS")
    if legacy:
        assert 1 in encoders and encoders <= {0, 1}, encoders
        print("舊版檢視器持續收到 JPEG", frames)
    else:
        assert len(patches)>20, patches
        print("局部擷取合成完整視訊幀",len(patches))
        assert controls == [
            (b"K", 1, 29, 0), (b"K", 1, 46, 0), (b"K", 0, 46, 0), (b"K", 0, 29, 0),
            (b"P", 1, 0, 0), (b"P", 1, 639, 359), (b"P", 0, 639, 359),
            (b"P", 4, 7, 9), (b"P", 0, 7, 9),
            (b"P", 0, 317, 123), (b"P", 8, 317, 123), (b"P", 0, 317, 123),
        ], controls
        print("被控端已收到組合鍵、跨畫面拖曳、右鍵與指定位置滾輪")
        assert encoders.intersection({2, 3, 4}), encoders
        print("雙端已完成 H.264 協商及連續畫面驗證", frames, sorted(encoders))
finally:
    for proc in (viewer, host):
        if proc is not None:
            proc.kill()
            proc.wait()
    thread.join(timeout=2)
