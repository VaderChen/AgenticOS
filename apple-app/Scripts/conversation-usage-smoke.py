"""在隔離的 Mac Debug App 核對既有桌面使用量視窗、CLI 和持續連線的 MCP。"""
import argparse
from http.server import BaseHTTPRequestHandler, HTTPServer
import threading
import json
import os
from pathlib import Path
import plistlib
import select
import subprocess
import time
from tempfile import TemporaryDirectory
from uuid import uuid4


def request(process, number, method, params):
    body = dict(jsonrpc="2.0", id=number, method=method, params=params)
    process.stdin.write(json.dumps(body) + "\n")
    process.stdin.flush()
    assert select.select([process.stdout], [], [], 5)[0], "用量服務未回覆"
    result = json.loads(process.stdout.readline())
    assert result["id"] == number
    return result


def usage(process, number, **args):
    reply = request(process, number, "tools/call", {"name": "apple_conversation_usage", "arguments": args})["result"]
    assert reply["isError"] == bool(args)
    assert json.loads(reply["content"][0]["text"]) == reply["structuredContent"]
    return reply["structuredContent"]


def verify_panels(root):
    # 使用系統內建文字辨識，避免開到別的視窗或只有時鐘變化也算通過。
    swift = """
    import Foundation
    import Vision
    for name in CommandLine.arguments.dropFirst() {
        let request = VNRecognizeTextRequest()
        request.recognitionLanguages = ["zh-Hant", "en-US"]
        request.usesLanguageCorrection = false
        try VNImageRequestHandler(url: URL(fileURLWithPath: name)).perform([request])
        let text = (request.results ?? []).compactMap { $0.topCandidates(1).first?.string }.joined()
        print(text.filter { !$0.isWhitespace })
    }
    """
    images = [root / (name + ".png") for name in ("usage-latest", "usage-total", "activity", "activity-partial", "activity-done")]
    with TemporaryDirectory() as scratch:
        src = Path(scratch) / "ReadUsage.swift"
        exe = Path(scratch) / "read-usage"
        src.write_text(swift)
        subprocess.run(["xcrun", "swiftc", src, "-o", exe], check=True, timeout=90)
        text = subprocess.check_output([exe, *images], text=True, timeout=90)
    latest, total, live, partial, done = text.splitlines()
    assert "0/3" in live and "1/3" in partial, (live, partial)
    def tool_names(line):
        return "".join(char for char in line.lower() if char.isalpha())
    assert any(name in tool_names(live) for name in ("textstats", "calculate")), live
    assert all(name not in tool_names(done) for name in ("textstats", "calculate")), done
    assert all(value in latest for value in ["150", "22", "3/12", "40/100", "40.0%"]), latest
    assert all(value in total for value in ["450", "42", "3/32", "190/400", "47.5%"]), total


class Model(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_POST(self):
        raw = self.rfile.read(int(self.headers["Content-Length"]))
        data = json.loads(raw)
        outputs = [x for x in data["input"] if x["type"] == "function_call_output"]
        if data["model"] in ("cancel", "failure"):
            if data["model"] == "cancel":
                assert not outputs
                names = ["text_stats", "text_stats", "desktop_open_background", "calculate"]
            elif len(outputs) == 2:
                # 已執行修改及唯讀工具，但模型的最後一輪連線失敗。
                self.send_error(503)
                return
            else:
                names = ["calculate" if outputs else "desktop_open_background"]
            items = [dict(type="function_call", name=name, call_id=str(len(outputs) + i),
                          arguments='{"id":"calculator","target":"new"}' if name == "desktop_open_background" else "{}")
                     for i, name in enumerate(names)]
        elif not outputs:
            items = [dict(type="function_call", name=name, call_id=str(i),
                          arguments='{"id":"calculator","target":"new"}' if name == "desktop_open_background" else "{}")
                     for i, name in enumerate(["calculate", "text_stats", "text_stats", "desktop_open_background"])]
        else:
            assert [x["call_id"] for x in outputs] == ["0", "1", "2", "3"]
            assert [json.loads(x["output"]) for x in outputs] == [{"error": "私密測試錯誤"}, 42, 42, 42]
            # 模擬修改工具已成功，模型暫時忙碌。重試只能重送完全相同的結果。
            if self.server.first_result is None:
                self.server.first_result = raw
                self.server.first_time = time.monotonic()
                self.send_response(503)
                self.send_header("Retry-After", "3")
                self.end_headers()
                return
            assert raw == self.server.first_result and time.monotonic() - self.server.first_time >= 2.95
            items = [dict(type="message", content=[dict(type="output_text", text="完成")])]
        body = json.dumps(dict(output=items)).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


def check(executable, root, process, port, codex=False):
    def cli():
        return json.loads(subprocess.check_output([executable, "--conversation-usage"], timeout=5))

    def storage(number, **args):
        result = request(process, number, "tools/call", {
            "name": "apple_conversation_storage", "arguments": args
        })["result"]
        snapshot = result["structuredContent"]
        assert result["isError"] == bool(args) and json.loads(result["content"][0]["text"]) == snapshot
        assert all(secret not in str(snapshot) for secret in ("私密", "測試工具", "text_stats", str(root)))
        if not args:
            assert snapshot == json.loads(subprocess.check_output([executable, "--conversation-storage"], timeout=5))
        return snapshot

    def turns(number, *, error=False, **args):
        result = request(process, number, "tools/call", {
            "name": "apple_conversation_turns", "arguments": args
        })["result"]
        fields = result["structuredContent"]
        assert result["isError"] == error == ("error" in fields), fields
        assert json.loads(result["content"][0]["text"]) == fields
        assert all(secret not in str(fields) for secret in (
            "私密", "測試工具", "text_stats", "calculate", "desktop_open_background", "calculator", str(root)))
        return fields

    def turn_cli(*args, error=False):
        result = subprocess.run([executable, "--conversation-turns", *args], capture_output=True, timeout=5)
        fields = json.loads(result.stdout)
        assert (result.returncode != 0) == error == ("error" in fields), fields
        return fields

    request(process, 1, "initialize", {"protocolVersion": "2025-06-18"})
    process.stdin.write('{"jsonrpc":"2.0","method":"notifications/initialized"}\n')
    items = request(process, 2, "tools/list", {})["result"]["tools"]
    assert [v["name"] for v in items] == ["apple_conversation_usage", "apple_conversation_turns", "apple_conversation_storage"]
    assert items[2]["inputSchema"] == dict(type="object", properties={}, additionalProperties=False)
    assert storage(100) == {"available": False}
    assert "error" in storage(101, path="私密")
    assert subprocess.run([executable, "--conversation-storage", "私密"], capture_output=True, timeout=5).returncode != 0
    assert all(item["annotations"]["readOnlyHint"] for item in items)
    props = items[1]["inputSchema"]["properties"]
    assert props["filter"]["enum"] == ["all", "tools", "failed", "reused", "incomplete", "retried"]
    assert props["min_duration_ms"] == dict(type="integer", minimum=1, maximum=4294967295)
    for number, value in enumerate((True, -1, 0, 1.5, "5", 4294967296), 80):
        turns(number, min_duration_ms=value, error=True)
    for value in ("0", "-1", "1.5", "4294967296"):
        turn_cli("--min-duration-ms", value, error=True)
    turn_cli("--min-duration-ms", "1", "--min-duration-ms", "2", error=True)
    assert props["limit"]["minimum"] == 1 and props["limit"]["maximum"] == 20
    assert turns(20) == turn_cli() == {"available": False}
    for n, args in enumerate((dict(limit=True), dict(limit="1"), dict(limit=0), dict(limit=21),
                              dict(filter="missing"), dict(text=True), dict(cursor="")), 21):
        turns(n, error=True, **args)
    for options in (["--limit", "21"], ["--filter", "missing"], ["--limit", "1", "--limit", "2"],
                    ["--cursor"], ["--other", "1"]):
        turn_cli(*options, error=True)
    assert "tool_reviews_pending" in items[0]["description"]
    assert usage(process, 3) == cli() == {"available": False}
    assert "error" in usage(process, 4, text=True)
    invalid = request(process, 7, "tools/call", {"name": "apple_display_settings", "arguments": {}})
    assert invalid["error"]["code"] == -32602
    env = dict(os.environ, AGENTICOS_TOOL_TEST_PORT=str(port), AGENTICOS_REVIEW_STOP="1", AGENTICOS_NATIVE_SMOKE_ROOT=str(root), AGENTICOS_NATIVE_SMOKE_PHASE="conversation-usage-a")
    with (root / "run.log").open("x") as log:
        app = subprocess.Popen([executable, "-appResolution", "1080p"], env=env, stdout=log, stderr=log)
        try:
            deadline = time.monotonic() + 90
            while not (root / "usage-latest.png").exists():
                assert app.poll() is None and time.monotonic() < deadline, "未能開啟使用量視窗"
                time.sleep(0.1)
            snapshot = cli()
            assert snapshot == usage(process, 5), snapshot
            history, = (root / "Environments").glob("*/conversation.json")
            original = history.read_bytes()
            start = storage(102)
            assert start == dict(available=True, entries=7, file_bytes=len(original),
                                 allocated_bytes=history.stat().st_blocks * 512, tool_text_bytes=len(tool_text.encode()),
                                 stored_tool_bytes=start["stored_tool_bytes"], compressed_tools=1)
            assert 0 < start["stored_tool_bytes"] < start["tool_text_bytes"]
            assert "reply_timing" not in snapshot
            display = json.loads(subprocess.check_output([executable, "--display-status"], timeout=5))
            assert "framebuffer" in display and "latest" not in display and "total" not in display
            assert snapshot["tool_reviews"] == [] and snapshot["tool_reviews_saved"]
            assert snapshot["tool_reviews_pending"] == 0
            assert snapshot["available"] and snapshot["replies"] == 3 and snapshot["tracked_replies"] == 2
            assert snapshot["tool_calls"] == 1 and snapshot["tool_attempt"] is None
            assert snapshot["latest"] == dict(rounds=2, input_rounds=2, input_tokens=150, output_rounds=2,
                output_tokens=22, cache_rounds=1, cached_input_tokens=40, cache_base_tokens=100,
                reasoning_rounds=1, reasoning_output_tokens=3, reasoning_base_tokens=12)
            assert snapshot["total"] == dict(rounds=3, input_rounds=3, input_tokens=450, output_rounds=3,
                output_tokens=42, cache_rounds=2, cached_input_tokens=190, cache_base_tokens=400,
                reasoning_rounds=2, reasoning_output_tokens=3, reasoning_base_tokens=32)
            assert "私密" not in json.dumps(snapshot, ensure_ascii=False)
            (root / "usage.json").write_text(json.dumps(snapshot, indent=2))
            old = dict(executions=0, failed=0, reused=0, untracked=1, duration_ms=None, longest_ms=None)
            assert snapshot["tool_activity"] == dict(running=0, batch=None, total=old, latest=old)
            while not (root / "activity.png").exists():
                assert app.poll() is None and time.monotonic() < deadline, "沒有工具執行畫面"
                time.sleep(0.1)
            live = usage(process, 8)
            assert live == cli() and live["tool_activity"]["running"] in (1, 2)
            assert live["tool_activity"]["total"] == old
            attempt = live["tool_attempt"]
            assert attempt["status"] == "running" and attempt["sent"] == live["tool_activity"]["running"]
            assert attempt["unconfirmed"] == attempt["sent"] and not attempt["writes"]
            batch = live["tool_activity"]["batch"]
            assert batch == dict(total=3, queued=3-live["tool_activity"]["running"], completed=0, coalesced=1, failed=0)
            first = turns(30, limit=2)
            assert first == turn_cli("--limit", "2") and first["replies"] == 3 and first["filter"] == "all"
            assert [row["number"] for row in first["items"]] == [3, 2]
            assert first["items"][0] == dict(number=3, usage=snapshot["latest"], tool_calls=1, tool_activity=old)
            cursor = first["next_cursor"]
            assert cursor and len(cursor) <= 96
            turns(31, cursor=cursor, filter="tools", error=True)
            (root / "release").touch()
            while not (root / "activity-partial.png").exists():
                assert app.poll() is None and time.monotonic() < deadline, "未收到部分完成的進度"
                time.sleep(0.1)
            partial = usage(process, 10)
            assert partial == cli() and partial["tool_activity"]["running"] == 1
            assert partial["tool_activity"]["total"] == old
            batch = partial["tool_activity"]["batch"]
            assert batch == dict(total=3, queued=1, completed=1, coalesced=1, failed=1)
            assert turns(32, limit=2) == first
            assert storage(103) == start
            for snapshot in (live, partial):
                assert all(secret not in str(snapshot) for secret in ("私密", "text_stats", "calculate", "desktop_open_background", "calculator"))
            (root / "finish").touch()
            while not (root / "model-retry.png").exists():
                assert app.poll() is None and time.monotonic() < deadline, "未出現重試等待提示"
                time.sleep(0.025)
            waiting = usage(process, 50)
            assert waiting == cli() and waiting["model_retry"] == dict(attempt=1, http_status=503, delay_ms=3000)
            assert waiting["tool_attempt"]["writes"] == 1 and not waiting["tool_attempt"]["unconfirmed"]
            assert waiting["replies"] == 3 and waiting["total"] == snapshot["total"]
            assert "reply_timing" not in waiting
            assert turns(51, filter="retried")["items"] == []
            while not (root / "activity-done.png").exists():
                assert app.poll() is None and time.monotonic() < deadline, "工具未正常完成"
                time.sleep(0.1)
            done = usage(process, 9)
            assert done == cli() and "私密" not in json.dumps(done, ensure_ascii=False)
            assert "calculate" not in str(done) and "text_stats" not in str(done)
            assert "model_retry" not in done and done["latest"]["rounds"] == 2
            assert done["total"]["rounds"] == 5 and done["total"]["input_tokens"] == 450
            for key in ("latest", "total"):
                assert done[key]["retries"] == 1 and done[key]["retry_delay_ms"] == 3000
            activity = done["tool_activity"]
            assert activity["batch"] is None and not activity["running"] and done["tool_calls"] == 5
            latest = activity["latest"]
            assert latest["duration_ms"] >= latest["longest_ms"] >= 500
            assert latest == dict(executions=3, failed=1, reused=1, untracked=0,
                                  duration_ms=latest["duration_ms"], longest_ms=latest["longest_ms"])
            assert activity["total"] == dict(latest, untracked=1)
            all_turns = turns(33)
            rows = all_turns["items"]
            assert all_turns == turn_cli() and all_turns["next_cursor"] is None and all_turns["replies"] == 4
            timing = done["reply_timing"]["latest"]
            assert timing["summary_ms"] == 0 and timing["first_preview_ms"] is None
            assert timing["tool_wait_ms"] >= latest["longest_ms"] - 1
            assert timing["retry_wait_ms"] >= 2950
            assert timing["duration_ms"] >= timing["tool_wait_ms"] + timing["retry_wait_ms"]
            assert done["reply_timing"]["total"] == dict(timed_replies=1, duration_ms=timing["duration_ms"],
                longest_ms=timing["duration_ms"], average_ms=timing["duration_ms"], preview_replies=0,
                average_first_preview_ms=None, summary_ms=0, tool_wait_ms=timing["tool_wait_ms"], retry_wait_ms=timing["retry_wait_ms"])
            assert rows[0] == dict(number=4, usage=done["latest"], tool_calls=4, tool_activity=latest, timing=timing)
            for number, threshold in enumerate((1, timing["duration_ms"], timing["duration_ms"] + 1), 90):
                slow = turns(number, filter="retried", min_duration_ms=threshold)
                assert slow == turn_cli("--filter", "retried", "--min-duration-ms", str(threshold))
                assert slow == dict(all_turns, filter="retried", min_duration_ms=threshold,
                                    items=rows[:1] if threshold <= timing["duration_ms"] else [])
            assert rows[1:3] == first["items"] and rows[-1]["usage"] is None
            older = turns(34, cursor=cursor)
            assert older == turn_cli("--cursor", cursor) == dict(all_turns, items=rows[-1:])
            assert older["items"][0]["number"] == 1
            for n, (key, selected) in enumerate((("tools", rows[:2]), ("failed", rows[:1]),
                                                 ("reused", rows[:1]), ("incomplete", rows[::3]),
                                                 ("retried", rows[:1])), 60):
                assert turns(n, filter=key) == turn_cli("--filter", key) == dict(all_turns, filter=key, items=selected)
            (root / "turns.json").write_text(json.dumps(all_turns, indent=2))
            for width in (360, 660):
                assert (root / f"turns-{width}.png").stat().st_size > 4000
            (root / "tools.json").write_text(json.dumps(dict(live=live["tool_activity"], partial=partial["tool_activity"], done=activity), indent=2))
            assert done["tool_attempt"] == dict(status="completed", planned=3, sent=3, replied=3,
                failed=1, writes=1, unconfirmed_writes=0, coalesced=1, not_sent=0, unconfirmed=0)
            saved = history.read_bytes()
            rows = json.loads(saved)
            assert rows[:7] == json.loads(original) and rows[5]["text"].encode() == tool_text.encode()
            current = storage(104)
            assert current["entries"] == len(rows) and current["file_bytes"] == len(saved)
            assert current["tool_text_bytes"] == sum(len(row["text"].encode()) for row in rows if row["kind"] == "tool")
            assert current["compressed_tools"] == 1
            assert current["allocated_bytes"] == history.stat().st_blocks * 512
            if current["incremental"]:
                assert saved.startswith(original[:-1] + b",") and current["last_write_bytes"] == len(saved)-len(original)+1
            else:
                assert current["last_write_bytes"] == len(saved)
            for width in (340,620):
                assert (root / f"storage-{width}.png").stat().st_size > 4000
            if codex:
                import sys
                sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tests"))
                from mcp_codex_interop_smoke import invoke
                result = invoke(executable, ["--conversation-mcp"], "apple_conversation_storage", {}, restrict=True)
                assert result["structuredContent"] == current
            (root / "storage.json").write_text(json.dumps(current, indent=2))
            (root / "review").touch()
            reviews = []
            assert done["tool_reviews"] == [] and done["tool_reviews_saved"]
            def interrupted(key, number, expected):
                while not (root / (key+"-720.png")).exists():
                    assert app.poll() is None and time.monotonic() < deadline, key
                    time.sleep(0.05)
                current = usage(process, number)
                stamp = current["tool_reviews"][0]["recorded_at_ms"]
                assert abs(stamp/1000 - time.time()) < 60
                reviews.insert(0, dict(expected, recorded_at_ms=stamp, reviewed=False))
                assert current == cli() == dict(done, tool_attempt=expected, tool_reviews=reviews,
                                                tool_reviews_pending=len(reviews)), current
                assert history.read_bytes() == saved
                assert all(secret not in str(current) for secret in ("私密", "text_stats", "calculate", "desktop_open_background", "calculator"))
                (root / (key+".json")).write_text(json.dumps(current["tool_attempt"], indent=2))
            interrupted("cancelled", 11, dict(status="cancelled", planned=3, sent=2, replied=1,
                failed=1, writes=1, unconfirmed_writes=1, coalesced=1, not_sent=1, unconfirmed=1))
            (root / "next-review").touch()
            interrupted("failed", 12, dict(status="failed", planned=2, sent=2, replied=2,
                failed=0, writes=1, unconfirmed_writes=0, coalesced=0, not_sent=0, unconfirmed=0))
            (root / "finish-review").touch()
            while not (root / "in-flight").exists():
                assert app.poll() is None and time.monotonic() < deadline
                time.sleep(0.05)
            live = cli()
            assert live["tool_reviews"] == reviews and live == usage(process, 13)
            pending = live["tool_attempt"]
            assert pending["status"] == "running" and pending["unconfirmed_writes"] == 1
            # 只終止本測試啟動的子程序。模型和工具皆為本機模擬，沒有真實修改。
            app.kill()
            assert app.wait(timeout=10) < 0
            archive = history.with_name("tool-reviews.json")
            before = archive.read_bytes()
            assert len(before) < 8192 and history.read_bytes() == saved
            assert all(secret not in before.decode() for secret in ("私密", "text_stats", "desktop_open_background", "calculator"))
            assert cli() == usage(process, 14) == {"available": False}
            assert turns(39) == turn_cli() == {"available": False}
            env.pop("AGENTICOS_REVIEW_STOP")
            env.pop("AGENTICOS_TOOL_TEST_PORT")
            env["AGENTICOS_REVIEW_REOPEN"] = "1"
            app = subprocess.Popen([executable, "-appResolution", "1080p"], env=env, stdout=log, stderr=log)
            while not (root / "review-history.png").exists():
                assert app.poll() is None and time.monotonic() < deadline
                time.sleep(0.05)
            restored = cli()
            assert storage(105) == {k:v for k,v in current.items() if k not in ("incremental","last_write_bytes")}
            assert turns(40) == turn_cli() == all_turns
            turns(41, cursor=cursor, error=True)
            turn_cli("--cursor", cursor, error=True)
            stamp = restored["tool_reviews"][0]["recorded_at_ms"]
            recovered = dict(pending, status="interrupted", recorded_at_ms=stamp, reviewed=False)
            assert restored == usage(process, 15) == dict(done, tool_attempt=None, tool_reviews_pending=3,
                                                         tool_reviews=[recovered, *reviews]), restored
            assert archive.read_bytes() == before and history.read_bytes() == saved
            (root / "recovered.json").write_text(json.dumps(restored["tool_reviews"],indent=2))
            # 查詢用的 MCP 不可代替使用者核對。標記不會消除修改未確認的事實。
            assert "error" in usage(process, 17, reviewed=True) and cli() == restored
            (root / "mark-reviewed").touch()
            while not (root / "review-marked.png").exists():
                assert app.poll() is None and time.monotonic() < deadline
                time.sleep(0.05)
            marked = cli()
            assert marked == usage(process, 18) == dict(restored, tool_reviews_pending=2,
                tool_reviews=[dict(recovered, reviewed=True), *reviews]), marked
            assert "checkpoint" not in json.loads(archive.read_bytes())
            assert history.read_bytes() == saved
            (root / "marked.json").write_text(json.dumps(marked, indent=2))
            (root / "remove-reviewed").touch()
            while not (root / "removed-reviewed").exists():
                assert app.poll() is None and time.monotonic() < deadline
                time.sleep(0.05)
            assert cli() == usage(process, 19) == dict(marked, tool_reviews=reviews)
            assert len(json.loads(archive.read_bytes())["records"]) == 2 and history.read_bytes() == saved
            (root / "clear-reviews").touch()
            while not (root / "cleared").exists():
                assert app.poll() is None and time.monotonic() < deadline
                time.sleep(0.05)
            assert not archive.exists() and history.read_bytes() == saved
            assert cli() == usage(process, 16) == dict(done, tool_attempt=None)
            assert turns(42) == all_turns
            (root / "verified").touch()
            assert app.wait(timeout=15) == 0
            assert json.loads((root / "conversation-usage-a.json").read_text())["success"]
        finally:
            if app.poll() is None:
                app.terminate()
                app.wait(timeout=10)
    assert usage(process, 6) == cli() == {"available": False}
    assert turns(43) == turn_cli() == {"available": False}
    assert storage(106) == {"available": False}


tool_text = "".join(f"私密工具/資料/{i}/清單.txt\t資料備註🧾\n" for i in range(2200))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", type=Path, required=True)
    parser.add_argument("--codex", action="store_true", help="透過隔離的 Codex App Server 比對儲存統計")
    parser.add_argument("--root", type=Path, required=True, help="已安裝單一環境且沒有對話的專用測試目錄")
    args = parser.parse_args()
    contents = args.app.resolve() / "Contents"
    if plistlib.loads((contents / "Info.plist").read_bytes())["CFBundleIdentifier"] != "dev.agenticos.apple.local-desktop-smoke":
        parser.error("請指定隔離的 local-desktop-smoke Debug App")
    root = args.root.resolve()
    folder, = (root / "Environments").glob("*/manifest.json")
    assert root in folder.resolve().parents and not (root / "usage-latest.png").exists()
    assert not (folder.parent / "tool-reviews.json").exists()
    def entry(kind, **fields):
        return dict(kind=kind, id=str(uuid4()), text="私密測試內容", **fields)

    with (folder.parent / "conversation.json").open("x") as out:
        json.dump([entry("user"), entry("assistant"), entry("user"),
                   entry("assistant", usage=[dict(input=300, output=20, cached=150, reasoning=0)]),
                   entry("user"), dict(entry("tool", tool="私密工具"), text=tool_text),
                   entry("assistant", usage=[dict(input=50, output=10), dict(input=100, output=12, cached=40, reasoning=3)])], out,
                  ensure_ascii=False, separators=(",", ":"))
    with subprocess.Popen([contents / "MacOS/AgenticOS", "--conversation-mcp"], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, text=True) as process:
        try:
            with HTTPServer(("127.0.0.1", 0), Model) as server:
                server.first_result = None
                threading.Thread(target=server.serve_forever, daemon=True).start()
                try:
                    check(contents / "MacOS/AgenticOS", root, process, server.server_port, args.codex)
                finally:
                    server.shutdown()
        finally:
            process.stdin.close()
            process.wait(timeout=5)
    verify_panels(root)
    print("對話儲存空間、工具文字還原、追加、重啟、內容隔離、CLI 及唯讀 MCP 通過。")
    print("逐輪用量、寬窄版明細、六種篩選、耗時下限、工具批次等待、重試前後的用量與派送次數、進行中排除、跨新增續頁、重啟後拒絕舊游標、CLI 與 MCP 一致性通過。")
    print("最近回覆、累計、舊對話、執行中工具、排隊、部分完成、重用、耗時、取消、中斷、遲到回覆、強制結束後恢復、逐筆核對、只清除已核對、全部清除、歷史隔離、CLI、唯讀 MCP 與桌面結束後清除讀值通過。")


if __name__ == "__main__":
    main()
