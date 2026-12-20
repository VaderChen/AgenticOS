"""以真實 stdio 連線驗證 MCP 工作佇列訂閱。Linux 額外用隔離的桌面測試通道攔住一筆要求。"""
import json
import os
import select
import socket
import subprocess
import sys
import time
from contextlib import contextmanager


URI = "agenticos://mcp/queue"
UPDATED = "notifications/resources/updated"
RESOURCE = {"uri": URI}


class Client:
    def __init__(self, proc, deferred):
        self.proc = proc
        self.deferred = deferred
        self.notices = 0

    def send(self, method, rid=None, **params):
        packet = dict(jsonrpc="2.0", method=method, params=params)
        if rid is not None:
            packet["id"] = rid
        self.proc.stdin.write((json.dumps(packet) + "\n").encode())

    def read(self):
        pipe = self.proc.stdout
        assert select.select([pipe], [], [], 5)[0], "等候 MCP 封包逾時"
        packet = json.loads(pipe.readline())
        if packet.get("method") == UPDATED:
            assert packet == dict(jsonrpc="2.0", method=UPDATED, params=RESOURCE), packet
            self.notices += 1
        return packet

    def reply(self, rid, code=None):
        while True:
            packet = self.read()
            if packet.get("method") != UPDATED:
                break
        assert packet["id"] == rid, packet
        if code is not None:
            assert packet["error"]["code"] == code, packet
            return
        return packet["result"]

    def subscribe(self, enabled=True):
        op = "resources/subscribe" if enabled else "resources/unsubscribe"
        self.send(op, "設定", **RESOURCE)
        assert self.reply("設定") == {}

    def status(self):
        self.send("resources/read", "狀態", **RESOURCE)
        row, = self.reply("狀態")["contents"]
        assert row["uri"] == URI
        status = json.loads(row["text"])
        assert status["pending"] == status["running"] + status["queued"]
        return status

    def call(self, rid, name="text_stats", token=None, **args):
        target = dict(name=name, arguments=args or {"text": "這段資料不應出現在通知中"})
        if self.deferred:
            target = dict(name="agenticos.call", arguments=target)
        if token is not None:
            target["_meta"] = dict(progressToken=token)
        self.send("tools/call", rid, **target)

    def changed_since(self, previous):
        if self.notices == previous:
            assert self.read().get("method") == UPDATED
        assert self.notices > previous

    def silent(self):
        assert not select.select([self.proc.stdout], [], [], .14)[0], "收到預期外的封包"


@contextmanager
def session(deferred, parallel, blocking=False, version="2025-11-25"):
    tools = "text_stats,desktop_mail_compose" if blocking else "text_stats"
    command = [sys.argv[1], "--mcp", "--allow", tools]
    if deferred:
        command.append("--defer-tools")
    if parallel:
        command.append("--parallel-queries")
    with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0) as proc:
        try:
            client = Client(proc, deferred)
            client.send("initialize", 1, protocolVersion=version)
            hello = client.reply(1)
            assert hello["protocolVersion"] == version
            assert hello["capabilities"]["resources"]["subscribe"] is True
            client.send("resources/subscribe", 2, **RESOURCE)
            client.reply(2, -32002)
            client.send("notifications/initialized")
            yield client
            if not proc.stdin.closed:
                proc.stdin.close()
            assert proc.wait(timeout=5) == 0
            for line in proc.stdout:
                assert json.loads(line) == dict(jsonrpc="2.0", method=UPDATED, params=RESOURCE)
        finally:
            if proc.poll() is None:
                proc.kill()


def check(deferred, parallel):
    with session(deferred, parallel) as c:
        for command in ("resources/subscribe", "resources/unsubscribe"):
            c.send(command, "缺少")
            c.reply("缺少", -32602)
            for uri, code in [(None, -32602), (23, -32602), (URI + "/other", -32002),
                              ("agenticos://mcp/tools/text_stats", -32002)]:
                c.send(command, "無效", uri=uri)
                c.reply("無效", code)
        c.send("resources/subscribe", **RESOURCE)  # 缺少 id 的通知不可改變訂閱。
        c.call(10)
        assert not c.reply(10)["isError"] and c.notices == 0
        c.silent()
        c.subscribe()
        c.subscribe()
        assert c.status()["pending"] == 0
        c.send("notifications/cancelled", requestId=666)
        c.silent()
        assert c.notices == 0
        ids = set(range(20, 68))
        for rid in sorted(ids):
            c.call(rid)
        while ids:
            packet = c.read()
            if packet.get("method") != UPDATED:
                ids.remove(packet["id"])
                assert not packet["result"]["isError"]
        c.changed_since(0)
        assert c.status()["pending"] == 0
        c.subscribe(False)
        c.subscribe(False)
        count = c.notices
        assert 0 < count < 48
        c.call("取消之後")
        assert not c.reply("取消之後")["isError"] and c.notices == count
        c.silent()
        c.subscribe()
        c.call("再訂閱", token="進度")
        for step in (0, 1):
            packet = c.read()
            while packet.get("method") == UPDATED:
                packet = c.read()
            assert packet["method"] == "notifications/progress"
            assert packet["params"]["progressToken"] == "進度"
            assert packet["params"]["progress"] == step
        assert not c.reply("再訂閱")["isError"]
        c.changed_since(count)
        print("按需" if deferred else "一般", "並行" if parallel else "循序",
              "48 筆請求合併為", count, "則通知，取消、再訂閱和連線回收通過")


def close_input():
    for version in ("2024-11-05", "2025-03-26", "2025-06-18", "2025-11-25"):
        with session(False, False, version=version) as c:
            c.send("resources/subscribe", 3, **RESOURCE)
            c.call(4)
            c.proc.stdin.close()
            assert c.read() == dict(jsonrpc="2.0", id=3, result={})
            assert not c.reply(4)["isError"]
            c.changed_since(0)
    print("四版協定均先確認訂閱，關閉輸入後仍收到結果及變動通知")


def separate_connections():
    with session(False, True) as a, session(True, False) as b:
        a.subscribe()
        b.subscribe()
        a.call(11)
        assert not a.reply(11)["isError"]
        a.changed_since(0)
        b.silent()
        assert b.status()["pending"] == 0 and b.notices == 0
        b.send("resources/unsubscribe", "錯誤", uri="agenticos://mcp/tools/text_stats")
        b.reply("錯誤", -32002)
        b.call(11)
        assert not b.reply(11)["isError"]
        b.changed_since(0)
    print("兩條連線互不干擾，無效的停止要求不影響原訂閱")


def broken_output():
    # 寫出第一次訂閱回覆失敗時，仍要釋放剛啟動的工作者，不能永久卡在 join。
    command = [sys.argv[1], "--mcp", "--allow", "text_stats"]
    with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, bufsize=0) as proc:
        try:
            client = Client(proc, False)
            client.send("initialize", 1, protocolVersion="2025-11-25")
            client.reply(1)
            client.send("notifications/initialized")
            proc.stdout.close()
            client.send("resources/subscribe", 2, **RESOURCE)
            proc.stdin.close()
            assert proc.wait(timeout=5) == 1
            assert b"panic" not in proc.stderr.read()
        finally:
            if proc.poll() is None:
                proc.kill()
    print("確認訂閱時輸出管道中斷，程序回報錯誤並正常退出")


def blocked():
    # 僅在獨立的測試容器使用。全程攔住桌面開啟請求，沒有外部派送。
    with socket.socket(socket.AF_UNIX) as server, session(False, False, True) as c:
        server.settimeout(5)
        server.bind("\0agenticos-open-v1-" + str(os.geteuid() or 1000))
        server.listen()
        threads = f"/proc/{c.proc.pid}/task"
        count = len(os.listdir(threads))
        c.subscribe()
        c.subscribe()
        assert len(os.listdir(threads)) == count + 1
        c.call(11, "desktop_mail_compose", request='{"subject":"hold"}')
        with server.accept()[0] as channel:
            channel.settimeout(5)
            assert channel.makefile("rb").read() == b"lmailto:?subject=hold"
            c.changed_since(0)
            assert c.status()["running"] == 1
            previous = c.notices
            for rid in range(100, 163):
                c.call(rid)
            c.call(200)
            c.reply(200, -32000)
            c.changed_since(previous)
            full = c.status()
            assert full["pending"] == 64 and full["rejectedFull"] == 1
            previous = c.notices
            for rid in range(100, 163):
                c.send("notifications/cancelled", requestId=rid)
            c.changed_since(previous)
            status = c.status()
            assert status["pending"] == 1 and status["cancelled"] == 63
            c.subscribe(False)
            deadline = time.monotonic() + 1
            while len(os.listdir(threads)) > count and time.monotonic() < deadline:
                time.sleep(.01)
            assert len(os.listdir(threads)) == count
            c.send("notifications/cancelled", requestId=11)
            c.call(201)
            assert not c.reply(201)["isError"]
            c.silent()
            assert c.status()["pending"] == 0
    print("滿載時仍能讀取、取消及停止訂閱，通知工作者已回收")


for deferred in (False, True):
    for parallel in (False, True):
        check(deferred, parallel)
close_input()
separate_connections()
broken_output()
if "--isolated-linux" in sys.argv:
    blocked()
