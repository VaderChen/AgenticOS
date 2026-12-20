"""檢查 Chrome 網址轉送在連線未關閉時也能逐筆讀完。"""
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile

sandbox = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("linux/browser/sandbox")
# 直接執行沙箱的轉送命令，避免以一般檔案取代 socket 而漏測 sendfile。
command, = (line.strip().removesuffix(" & commands=$!")
            for line in sandbox.read_text().splitlines() if line.endswith(" & commands=$!"))
with tempfile.TemporaryDirectory() as root:
    fifo = Path(root, "commands", "open")
    fifo.parent.mkdir()
    os.mkfifo(fifo)
    sender, receiver = socket.socketpair()
    with sender, receiver, fifo.open("r+b", buffering=0) as channel:
        relay = subprocess.Popen(["sh", "-ec", 'runtime=$1; exec 5<&0; exec ' + command, "sh", root],
                                 stdin=receiver)
        try:
            for i in range(3):
                line = f"https://example.test/{i}\n".encode()
                sender.sendall(line)
                # 刻意等轉送端回到等待下一筆的狀態，再逐字讀取。
                reader = subprocess.Popen(
                    ["sh", "-ec", "sleep 0.1; IFS= read -r url; echo \"$url\""],
                    stdin=channel, stdout=subprocess.PIPE)
                try:
                    received, _ = reader.communicate(timeout=3)
                finally:
                    # 管線鎖未釋放時，先停止轉送端才能回收阻塞中的讀取程序。
                    if reader.poll() is None:
                        relay.kill()
                        reader.kill()
                        reader.wait()
                assert reader.returncode == 0
                assert received == line
            sender.shutdown(socket.SHUT_WR)
            assert relay.wait(timeout=3) == 0
        finally:
            relay.kill()
            relay.wait()
print("Chrome 網址轉送連線保持開啟，三筆網址均依序送達。")
