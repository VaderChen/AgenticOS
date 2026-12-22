"""在隔離的 Mac App 建立測試對話，只連線到本機模擬模型。"""
import argparse
from http.server import BaseHTTPRequestHandler, HTTPServer
import json
import os
from pathlib import Path
import plistlib
import subprocess
import threading
from uuid import uuid4


def check_usage(executable, enabled, length):
    data = json.loads(subprocess.check_output([executable, "--conversation-usage"], text=True, timeout=8))
    requests = [dict(id=1, method="initialize", params={"protocolVersion": "2025-06-18"}),
                dict(method="notifications/initialized"),
                dict(id=2, method="tools/call", params={"name":"apple_conversation_usage", "arguments":{}})]
    payload = "".join(json.dumps(dict(message, jsonrpc="2.0")) + "\n" for message in requests)
    reply = subprocess.check_output([executable, "--conversation-mcp"], input=payload, text=True, timeout=8)
    report, = [row["result"]["structuredContent"] for row in map(json.loads, reply.splitlines()) if row.get("id") == 2]
    assert data == report and data["auto_compact"] == enabled, data
    assert report["context_summary_bytes"] == length
    assert all(key not in str(data) for key in ("舊問題", "私有工具", "兩批摘要"))
    if not enabled:
        assert report["latest"]["rounds"] == 3 and report["latest"]["input_tokens"] == 90
        assert report["latest"]["retries"] == 1 and report["latest"]["retry_delay_ms"] == 350
        timing = report["reply_timing"]["latest"]
        assert timing["retry_wait_ms"] >= 345 and timing["summary_ms"] > 0 and timing["tool_wait_ms"] == 0
        assert timing["duration_ms"] >= timing["summary_ms"] + timing["retry_wait_ms"]
        assert timing["first_preview_ms"] is None and report["reply_timing"]["total"]["timed_replies"] == 1
        print("自動摘要與回覆計時", timing)


class Model(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_POST(self):
        payload = self.rfile.read(int(self.headers["Content-Length"]))
        request = json.loads(payload)
        assert self.path == "/v1/responses" and request["model"] == "fixture"
        raw = json.dumps(request["input"], ensure_ascii=False)
        assert "私有工具" not in raw and not request["store"]
        step = self.server.calls
        if step in (0, 2, 3):
            check_usage(self.server.executable, step != 3, 0 if step == 0 else len("兩批摘要".encode()))
        if step < 2:
            assert request["tools"] == [] and request["tool_choice"] == "none"
            assert "最近" not in raw and "新問題" not in raw
            if step == 0:
                assert "舊問題" in raw and "舊回答" in raw
            else:
                assert "第一批摘要" in raw and "最後一段" in raw
                if self.server.second_batch is None:
                    self.server.second_batch = payload
                    self.send_error(503)
                    return
                assert payload == self.server.second_batch
            answer = ["第一批摘要", "兩批摘要"][step]
        else:
            assert request["tools"] and request["tool_choice"] == "auto"
            assert "兩批摘要" in raw and "舊回答" not in raw and "最後一段" not in raw
            assert "最近三" in raw and "最近四" in raw
            assert request["input"][-1]["content"] == ["新問題", "再一題"][step - 2]
            answer = "測試回答"
        self.server.calls += 1
        result = dict(output=[dict(type="message", content=[dict(type="output_text", text=answer)])],
                      usage=dict(input_tokens=30, output_tokens=4))
        body = json.dumps(result).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", type=Path, required=True)
    parser.add_argument("--root", type=Path, required=True)
    args = parser.parse_args()
    contents = args.app.resolve() / "Contents"
    assert plistlib.loads((contents / "Info.plist").read_bytes())["CFBundleIdentifier"] == "dev.agenticos.apple.local-desktop-smoke"
    root = args.root.resolve()
    manifest, = (root / "Environments").glob("*/manifest.json")
    assert root in manifest.resolve().parents
    history = manifest.parent / "conversation.json"
    assert not (manifest.parent / "conversation-context.json").exists()
    phase = "conversation-context-a"
    assert not (root / (phase + ".json")).exists()

    def item(kind, text):
        return dict(id=str(uuid4()).upper(), kind=kind, text=text)

    rows = [item("user", "舊問題"), item("tool", "私有工具"), item("assistant", "舊回答" + "資料" * 12000 + "最後一段"),
            item("user", "第二題"), item("assistant", "第二答"), item("user", "最近三"),
            item("assistant", "第三答"), item("user", "最近四"), item("assistant", "第四答")]
    with history.open("x") as stream:
        json.dump(rows, stream)
    with HTTPServer(("127.0.0.1", 0), Model) as server:
        server.calls = 0
        server.second_batch = None
        server.executable = contents / "MacOS/AgenticOS"
        threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            env = dict(os.environ, AGENTICOS_NATIVE_SMOKE_ROOT=str(root), AGENTICOS_NATIVE_SMOKE_PHASE=phase,
                       AGENTICOS_CONTEXT_TEST_PORT=str(server.server_port))
            subprocess.run([contents / "MacOS/AgenticOS", "-appResolution", "720p"], env=env, check=True, timeout=100)
            report = json.loads((root / (phase + ".json")).read_text())
            assert report["success"] and server.calls == 4, (report, server.calls)
            assert json.loads(history.read_text())[:len(rows)] == rows
        finally:
            server.shutdown()
    print("Mac App 客體工具、分批摘要與第二批重試、原文與工具隔離、合計用量、關閉重用及清除通過。")


if __name__ == "__main__":
    main()
