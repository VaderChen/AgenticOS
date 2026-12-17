"""透過 AgenticOS 原生 UART 介面驗證 AgenticUART 韌體。"""
import argparse
import json
import secrets
import select
import subprocess
import time


def verify(port):
    with subprocess.Popen(["agenticos", "--uart", "session"], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, text=True) as process:
        def request(op, **fields):
            print(json.dumps(dict(op=op, **fields)), file=process.stdin, flush=True)
            if not select.select([process.stdout], [], [], 3)[0]:
                process.kill()
                raise TimeoutError("UART 服務無回應")
            result = json.loads(process.stdout.readline())
            if "error" in result:
                raise RuntimeError(result["error"])
            return result

        def read():
            response = request("read")
            if response.get("lost"):
                raise RuntimeError("接收緩衝區溢出")
            return bytes.fromhex(response["hex"])

        request("open", port=port, baud=115200, bits=8, parity="none", stop=1, flow="none")
        try:
            time.sleep(2)
            read()
            token = secrets.token_hex(8)
            commands = f"PING\r\nINFO\nECHO {token}\r".encode("ascii")
            if request("write", hex=commands.hex())["sent"] != len(commands):
                raise RuntimeError("命令未完整送出")
            deadline = time.monotonic() + 8
            data = bytearray()
            while time.monotonic() < deadline and len(data) < 8192:
                time.sleep(.1)
                data.extend(read())
                lines = bytes(data).decode("ascii", "replace").split("\r\n")[:-1]
                info = next((s for s in lines if s.startswith("INFO chip=ESP32")), "")
                alive = next((s for s in lines if s.startswith("ALIVE AgenticUART/1 ")), "")
                if "PONG AgenticUART/1" in lines and token in lines and info and alive:
                    print(info, alive, "PING、INFO、隨機回送和心跳通過", sep="\n")
                    return
            raise RuntimeError("未收到所有預期回覆")
        finally:
            request("close")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port", help="請先使用 agenticos --uart list 核對裝置名稱")
    verify(parser.parse_args().port)
