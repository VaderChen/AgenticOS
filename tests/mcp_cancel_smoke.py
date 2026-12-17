"""在隔離的 Linux 測試容器攔住模擬桌面回覆，驗證 MCP 取消與佇列順序。"""
import json
import os
from pathlib import Path
import select
import socket
import subprocess
import sys
import tempfile
import time

binary = sys.argv[1]


def check(deferred, parallel=False, slots=4):
    with tempfile.TemporaryDirectory() as tmp, socket.socket(socket.AF_UNIX) as server:
        uid = os.geteuid() or 1000
        if not os.geteuid():
            os.chown(tmp, uid, uid)
        server.settimeout(6)
        server.bind("\0agenticos-open-v1-"+str(uid))
        server.listen()
        policy = ["--allow", "desktop_mail_compose,document_create,text_stats,table_tools,table_query,table_join"]
        if deferred:
            policy.append("--defer-tools")
        if parallel:
            policy.append("--parallel-queries")
        env = dict(os.environ, AGENTICOS_MAX_PARALLEL_SAMPLES=str(slots))
        # 只限制這個新建的測試子程序，之後在同一條連線還原 CPU 集合。
        exercise = parallel and slots >= 4 and os.environ.get("AOS_MCP_AFFINITY_TEST") == "1"
        available = os.sched_getaffinity(0)
        def restrict():
            os.sched_setaffinity(0, {min(available)})
        p = subprocess.Popen([binary, "--mcp", *policy], env=env, stdin=subprocess.PIPE,
                             stdout=subprocess.PIPE, bufsize=0, preexec_fn=restrict if exercise else None)

        def send(method, params=None, rid=None):
            msg = dict(jsonrpc="2.0", method=method, params=params or {})
            if rid is not None:
                msg["id"] = rid
            p.stdin.write((json.dumps(msg)+"\n").encode())

        def receive(rid, timeout=6):
            assert select.select([p.stdout], [], [], timeout)[0], ("等候逾時", rid)
            reply = json.loads(p.stdout.readline())
            assert reply["id"] == rid, reply
            return reply

        def call(rid, name, args):
            target = dict(name=name, arguments=args)
            if deferred:
                target = dict(name="agenticos.call", arguments=target)
            if rid in (2, "2"):
                target["_meta"] = {"progressToken": "running" if rid == 2 else "queued"}
            send("tools/call", target, rid)

        def wait_for_idle(tids, tasks):
            deadline = time.monotonic() + 2.5
            while time.monotonic() < deadline:
                active = {t.name for t in tids.iterdir()}
                if active == {t.name for t in tasks}:
                    break
                time.sleep(.05)
            else:
                raise AssertionError(("閒置工作者未回收", active))
            print("閒置後回到原有執行緒", len(active))

        uri = "agenticos://mcp/queue"

        def snapshot():
            send("resources/read", {"uri": uri}, "snapshot")
            data, = receive("snapshot", 1.8)["result"]["contents"]
            assert data["uri"] == uri and data["mimeType"] == "application/json"
            status = json.loads(data["text"])
            assert status["parallelQueries"] is parallel
            assert status["pending"] == status["queued"] + status["running"]
            assert 0 <= status["bytes"] <= status["maxBytes"]
            return status

        def cancel(rid):
            send("notifications/cancelled", dict(requestId=rid, reason="測試取消"))

        try:
            send("initialize", dict(protocolVersion="2025-11-25"), 1)
            assert "resources" in receive(1)["result"]["capabilities"]
            send("resources/list", rid="early")
            assert receive("early")["error"]["code"] == -32002
            send("notifications/initialized")
            send("resources/list", rid="list")
            resource, = receive("list")["result"]["resources"]
            assert resource["uri"] == uri and resource["mimeType"] == "application/json"
            send("resources/templates/list", rid="templates")
            template, = receive("templates")["result"]["resourceTemplates"]
            assert template["uriTemplate"] == "agenticos://mcp/tools/{name}"
            for key in ["text_stats", "desktop_mail_compose", "unknown", "cli.text_stats", "calculate"]:
                tool_uri = template["uriTemplate"].format(name=key)
                send("resources/read", {"uri": tool_uri}, key)
                reply = receive(key)
                if key in policy[1].split(","):
                    item, = reply["result"]["contents"]
                    assert item["uri"] == tool_uri and json.loads(item["text"])["name"] == key
                else:
                    assert reply["error"]["code"] == -32002
            send("resources/read", {"uri": "agenticos://mcp/unknown"}, "unknown")
            assert receive("unknown")["error"]["code"] == -32002
            send("resources/read", {}, "invalid")
            assert receive("invalid")["error"]["code"] == -32602
            initial = snapshot()
            assert initial["pending"] == initial["bytes"] == 0 and initial["sample"] is None
            cancel(1)
            cancel("later")
            call(2, "desktop_mail_compose", dict(request='{"subject":"hold"}'))
            with server.accept()[0] as channel:
                channel.settimeout(5)
                assert channel.makefile("rb").read() == b"lmailto:?subject=hold"
                assert select.select([p.stdout], [], [], 2)[0]
                notice = json.loads(p.stdout.readline())
                assert notice["method"] == "notifications/progress"
                assert notice["params"]["progressToken"] == "running" and notice["params"]["progress"] == 0
                # 讓工作者等待桌面確認。字串與數字識別碼須分開處理。
                blocked = Path(tmp)/"should-not-exist.txt"
                call("2", "document_create", dict(path=str(blocked), request='{"text":"x"}'))
                status = snapshot()
                assert status["running"] == status["queued"] == 1
                assert str(blocked) not in json.dumps(status)
                if exercise:
                    tids = Path(f"/proc/{p.pid}/task")
                    # 同一條 MCP 連線反覆積壓、擴充及回收，保持桌面工作未完成。
                    for cycle in range(2):
                        if cycle:
                            for task in tids.iterdir():
                                os.sched_setaffinity(int(task.name), {min(available)})
                        batch = {f"busy-{cycle}-{i}": i for i in range(24)}
                        for rid, size in batch.items():
                            call(rid, "text_stats", dict(text="x"*size))
                        send("ping", rid="queued")
                        assert receive("queued")["result"] == {}
                        assert not select.select([p.stdout], [], [], .35)[0], "單核心限制下不應超車"
                        status = snapshot()
                        assert status["queuedQueries"] == len(batch)
                        assert status["sample"]["workers"] == 1 and status["sample"]["reason"]
                        tasks = list(tids.iterdir())
                        assert all(os.sched_getaffinity(int(t.name)) == {min(available)} for t in tasks)
                        for task in tasks:
                            os.sched_setaffinity(int(task.name), available)
                        # 不再寫入 stdin，驗證僅靠系統取樣就能恢復。
                        while batch:
                            assert select.select([p.stdout], [], [], 2)[0], "恢復核心後仍在等待"
                            reply = json.loads(p.stdout.readline())
                            assert reply["result"]["structuredContent"]["characters"] == batch.pop(reply["id"])
                        names = sorted((task/"comm").read_text().strip() for task in tids.iterdir())
                        print("恢復核心後完成 24 筆積壓要求", names)
                        if len(available) >= 4 and os.environ.get("AOS_MCP_EXPECT_FOUR") == "1":
                            assert {"mcp-query-2", "mcp-query-3"}.issubset(names), names
                        # 桌面回覆期限為三秒，第二次回收在取消桌面工作後再確認。
                        if cycle == 0:
                            wait_for_idle(tids, tasks)
                if parallel and slots > 1:
                    start = time.monotonic()
                    call("short", "text_stats", dict(text="中文"))
                    result = receive("short", 1.8)["result"]
                    assert result["structuredContent"]["characters"] == 2, result
                    for name, args, expected in (
                        ("table_tools", dict(text=" ID , ,值\n001,, 甲 ", action="clean"), "ID,值\n001,甲"),
                        ("table_query", dict(text="ID,值\n001,2\n002,3", query='{"header":true,"sum":[2]}'), "count,sum_2\n2,5"),
                        ("table_join", dict(text="ID\n001", lookup="ID,值\n001,甲", lookup_format="csv",
                                            join='{"left":[1],"right":[1]}'), "ID,值\n001,甲"),
                    ):
                        call(name, name, {**args, "from":"csv", "to":"csv"})
                        result = receive(name, 1.8)["result"]
                        assert result["structuredContent"]["text"] == expected, result
                    assert not blocked.exists()
                    print("按需" if deferred else "直接", "桌面等待中完成查詢", round((time.monotonic()-start)*1000), "ms")
                cancel("2")
                send("ping", rid="ping")
                assert receive("ping", 1.8)["result"] == {}
                def enqueue(rid):
                    if parallel and slots > 1:
                        send("tools/list", rid=rid)
                    else:
                        call(rid, "text_stats", dict(text="abc"))
                enqueue("later")
                # 取消排隊的寫入後只剩兩席被占用。
                for i in range(62):
                    if i == 0:
                        send("agenticos/describeTools", dict(names=["text_stats"]), rid=100+i)
                    else:
                        enqueue(100+i)
                enqueue(200)
                full = receive(200, 1.8)["error"]
                assert full["code"] == -32000 and full["data"]["dispatched"] is False
                assert full["data"]["pending"] == full["data"]["maxPending"] == 64
                status = snapshot()
                assert status["pending"] == status["maxPending"] == 64
                assert status["rejectedFull"] == status["cancelled"] == 1
                for i in range(62):
                    cancel(100+i)
                status = snapshot()
                assert status["cancelled"] == 63 and status["pending"] == 2
                enqueue("freed")
                start = time.monotonic()
                cancel(2)
                for rid in ("later", "freed"):
                    result = receive(rid, 1.8)["result"]
                    if parallel and slots > 1:
                        assert result["tools"]
                    else:
                        assert not result["isError"]
                elapsed = time.monotonic()-start
                assert elapsed < 2, elapsed
            cancel(2)
            send("tools/list", rid="last")
            assert receive("last")["result"]["tools"]
            if exercise:
                wait_for_idle(tids, tasks)
            status = snapshot()
            assert status["pending"] == status["bytes"] == 0
            assert status["cancelled"] == 64 and status["rejectedFull"] == 1
            p.stdin.close()
            assert p.wait(timeout=6) == 0
            assert p.stdout.read() == b""
            assert not blocked.exists()
            print("按需" if deferred else "直接", "取消後下一項完成", round(elapsed*1000), "ms")
        finally:
            if p.poll() is None:
                p.kill()
                p.wait()
            p.stdout.close()


for deferred in (False, True):
    check(deferred)
    check(deferred, True, 1)
    if len(os.sched_getaffinity(0)) > 1:
        check(deferred, True, 4)
