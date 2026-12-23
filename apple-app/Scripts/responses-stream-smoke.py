"""以本機 Responses 服務驗證隔離 Mac App 的預覽、工具往返與對話落盤。"""
import argparse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import plistlib
import subprocess
from tempfile import TemporaryDirectory
from threading import Event, Thread
import time
from uuid import uuid4


def wait_for(path, seconds=20):
    deadline = time.monotonic() + seconds
    while not path.exists():
        if time.monotonic() > deadline:
            raise TimeoutError(f"等候 {path.name} 逾時")
        time.sleep(0.025)
    return path.read_text()


def encoded(obj):
    return json.dumps(obj, ensure_ascii=False).encode()


def message(text):
    return {"type": "message", "role": "assistant", "content": [{"type": "output_text", "text": text}]}


def event(kind, **fields):
    return b"data: " + encoded(dict(type="response." + kind, **fields)) + b"\r\n\r\n"


def complete(*items, usage=None):
    return event("completed", response=dict(status="completed", output=items, usage=usage))


# 每筆依序指定 HTTP 狀態、Retry-After、本文。只在預期的重試後提供完整答案。
def error(code):
    return encoded(dict(error=dict(code=code)))


busy = event("failed", response=dict(status="failed", error=dict(code="server_error")))
early = b'data: {"type":"error","code":"overloaded_error"}\n\n'
hint = dict(type="function_call", call_id="call1", name="linux_uname", arguments="{}")
retry_cases = {
    "retry-json": [(503, None, b""), (429, "1", error("rate_limit_exceeded"))],
    "retry-stream": [(200, None, event("created", response=dict(output=[], usage=None)) + busy), (200, None, early)],
    "retry-date": [(429, "Sat, 01 Jan 2000 00:00:00 GMT", b"")],
    "retry-cancel": [(503, "5", b"")],
    "retry-limit": [(502, None, b""), (504, "0", b""), (529, "0", b"")],
    "no-retry-quota": [(429, "1", error("insufficient_quota"))],
    "no-retry-billing": [(429, "1", encoded(dict(error=dict(type="billing_hard_limit_reached"))))],
    "no-retry-missing": [(429, None, b"")],
    "no-retry-unreadable": [(429, "0", b"not-json")],
    "no-retry-untyped": [(429, "0", encoded(dict(error="insufficient_quota")))],
    "no-retry-429-output": [(429, "0", encoded(dict(output=[hint])))],
    "no-retry-excess": [(429, "0", b" " * 65537)],
    "no-retry-long": [(503, "6", b"")],
    "no-retry-invalid": [(503, "-1", b"")],
    "no-retry-auth": [(401, "0", error("server_error"))],
    "no-retry-preview": [(200, None, event("output_text.delta", delta="半段") + busy)],
    "no-retry-tool": [(200, None, event("output_item.added", output_index=0, item=hint) + early)],
    "no-retry-usage": [(200, None, event("in_progress", response=dict(usage=dict(input_tokens=2))) + busy)],
    "no-retry-output": [(200, None, event("failed", response=dict(error=dict(code="server_error"), output=[hint])))],
    "no-retry-reasoning": [(200, None, event("reasoning_text.delta", delta="內部資料") + busy)],
    "no-retry-context": [(200, None, event("failed", response=dict(error=dict(code="context_length_exceeded"))))],
}
successful = {"retry-json": [350, 1000], "retry-stream": [350, 1000], "retry-date": [350]}


class LocalModel(BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def do_POST(self):
        try:
            self.answer()
        except Exception as exc:
            self.server.errors.append(exc)
            self.close_connection = True
        finally:
            self.server.done.set()

    def retry(self, mode, state, raw):
        index = state["requests"] - 1
        row = retry_cases[mode]
        now = time.monotonic()
        assert state.setdefault("raw", raw) == raw, "重試時請求內容有變化"
        if index:
            assert now - state["time"] >= (0.33 if index == 1 else 0.98), "提前重送模型請求"
        state["time"] = now
        if index < len(row):
            status, after, body = row[index]
        else:
            assert mode in successful and index == len(row), "不應重送"
            counts = dict(input_tokens=21, output_tokens=3, retries=42, retryDelayMS=9999)
            item = message("完成重試")
            status, after = 200, None
            body = (encoded(dict(output=[item], usage=counts)) if mode == "retry-json"
                    else complete(item, usage=counts))
        self.send_response(status)
        if after is not None:
            self.send_header("Retry-After", after)
        stream = status == 200 and mode != "retry-json"
        self.send_header("Content-Type", "text/event-stream" if stream else "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def answer(self):
        assert self.path == "/v1/responses"
        raw = self.rfile.read(int(self.headers["Content-Length"]))
        req = json.loads(raw)
        mode = req["model"]
        state = self.server.cases[mode]
        state["requests"] += 1
        folder = state["root"]
        assert req["stream"] == (mode not in ("buffered", "retry-json")) and req["store"] is False
        assert req["input"][0]["role"] == "user"
        assert any(t["name"] == "linux_uname" for t in req["tools"])
        if mode in retry_cases:
            return self.retry(mode, state, raw)
        if mode == "redirect":
            self.send_response(307)
            self.send_header("Location", "/unexpected/responses")
            self.end_headers()
            return
        self.send_response(200)
        plain = mode in ("buffered", "fallback")
        self.send_header("Content-Type", "application/json" if plain else "text/event-stream; charset=utf-8")
        self.end_headers()
        if plain:
            counts = (dict(input_tokens=50, output_tokens=11, input_tokens_details=dict(cached_tokens=51),
                           output_tokens_details=dict(reasoning_tokens=0)) if mode == "buffered" else
                      dict(prompt_tokens=80, completion_tokens=21, prompt_tokens_details=dict(cached_tokens=0),
                           completion_tokens_details=dict(reasoning_tokens=7)))
            self.wfile.write(encoded({"status": "completed", "output": [message("直接回覆")], "usage": counts}))
            return
        tool = dict(type="function_call", id="fc1", call_id="call1", name="linux_uname", arguments="{}", status="completed")
        if mode in ("interleaved", "swapped-deltas"):
            other = dict(tool, id="fc2", call_id="call2", arguments="{ }")
            if state["requests"] == 1:
                # 同一項呼叫的不同片段交錯使用索引、項目識別碼與呼叫識別碼。
                delta = "function_call_arguments.delta"
                body = (event(delta, output_index=1, item_id="fc2", delta="{") +
                        event(delta, item_id="fc1", delta="{") +
                        event(delta, call_id="call2" if mode == "interleaved" else "call1", delta=" ") +
                        event(delta, output_index=0, delta="}") +
                        event(delta, item_id="fc2", delta="}") +
                        event("function_call_arguments.done", item_id="fc2", arguments="{ }"))
                self.wfile.write(body + complete(tool, other))
                return
            assert mode == "interleaved" and state["requests"] == 2
            assert req["input"][1:3] == [tool, other]
            assert req["input"][3:] == [dict(type="function_call_output", call_id=key, output="Linux aarch64")
                                       for key in ("call1", "call2")]
            self.wfile.write(complete(message("兩個呼叫均已核對")))
            return
        if mode == "tools" and state["requests"] == 1:
            self.wfile.write(b"\xef\xbb\xbf: keepalive\r\n\r\n")
            self.wfile.write(event("output_item.added", output_index=0, item=dict(tool, status="in_progress", arguments="")))
            self.wfile.write(event("function_call_arguments.delta", output_index=0, item_id="fc1", delta="{"))
            self.wfile.write(event("function_call_arguments.delta", output_index=0, item_id="fc1", delta="}"))
            self.wfile.write(event("function_call_arguments.done", output_index=0, item_id="fc1", arguments="{}"))
            self.wfile.write(event("output_item.done", output_index=0, item=tool))
            self.wfile.write(complete(tool, usage=dict(input_tokens=50, output_tokens=10, ignored="不應保留")))
            return
        if mode == "tools":
            assert state["requests"] == 2
            assert req["input"][-2] == tool
            assert req["input"][-1] == dict(type="function_call_output", call_id="call1", output="Linux aarch64")
        invalid = {
            "mismatch": event("output_item.added", output_index=1, item=tool) + complete(tool),
            "changed-name": event("output_item.done", output_index=0, item=dict(tool, name="another")) + complete(tool),
            "changed-args": event("function_call_arguments.done", item_id="fc1", arguments='{"x":1}') + complete(tool),
            "changed-delta": event("function_call_arguments.delta", output_index=0, delta='{"x":1}') + complete(tool),
            "cut-delta": event("function_call_arguments.delta", item_id="fc1", delta="{") + complete(tool),
            "invalid-delta": event("function_call_arguments.delta", item_id="fc1", delta={}) + complete(tool),
            "ambiguous-id": event("function_call_arguments.delta", item_id="fc1", delta="{}") +
                            complete(tool, dict(tool, call_id="call2")),
            "bad-item-id": event("function_call_arguments.delta", output_index=0, item_id=1, delta="{}") + complete(tool),
            "conflicting-id": event("output_item.done", output_index=0, item_id="other", item=tool) + complete(tool),
            "conflicting-args": event("output_item.done", item=tool, arguments="{ }") + complete(tool),
            "bad-batch": complete(tool, dict(tool, id="fc2", call_id="call2", arguments="{")),
            "unfinished-tool": complete(dict(tool, status="in_progress")),
        }
        if mode in invalid:
            self.wfile.write(invalid[mode])
            return
        self.wfile.write(event("reasoning_text.delta", delta="不應顯示的測試內容"))
        # 切在中文字元中間，並用兩個 data 欄位組成一份事件。
        data = 'event: response.output_text.delta\r\ndata: {"type":"response.output_text.delta",\r\ndata: "delta":"已收到"}\r\n\r\n'.encode()
        boundary = data.index("已".encode()) + 1
        self.wfile.write(data[:boundary])
        time.sleep(0.03)
        self.wfile.write(data[boundary:])
        # 沒看到預覽前不送完成訊號，排除整份下載後才更新畫面。
        assert wait_for(folder / "first-preview.txt", seconds=5) == "已收到"
        assert not (folder / "conversation.json").exists()
        if mode == "cancel":
            # 不再傳任何資料，App 仍須能在連線逾時之前自行結束。
            wait_for(folder / "send.json", seconds=3)
        elif mode == "failed":
            self.wfile.write(event("failed", response=dict(status="failed")) + complete(tool))
        elif mode == "done":
            self.wfile.write(b"data: [DONE]\n\n")
        elif mode == "changed-text":
            self.wfile.write(complete(message("內容已變更")))
        elif mode == "cut":
            self.wfile.write(complete(message("已收到半段"))[:-2])
        elif mode == "incomplete":
            self.wfile.write(event("incomplete", response=dict(status="incomplete", output=[tool])))
        elif mode == "tools":
            # 讓首段預覽與完成時間可獨立驗證。
            time.sleep(0.12)
            self.wfile.write(event("output_text.delta", delta=" Linux"))
            counts = dict(input_tokens=100, input_tokens_details=dict(cached_tokens=40),
                          output_tokens=12, output_tokens_details=dict(reasoning_tokens=3))
            self.wfile.write(complete(message("已收到 Linux aarch64。"), usage=counts))
        else:
            raise AssertionError(mode)


def verify(executable, server, mode, folder):
    token = str(uuid4()).upper()
    root = folder / token
    state = server.cases[mode] = dict(requests=0, root=root)

    def launch(phase):
        env = dict(os.environ, AGENTICOS_SMOKE_ID=token, AGENTICOS_SMOKE_ROOT=str(folder),
                   AGENTICOS_SMOKE_API=f"http://127.0.0.1:{server.server_port}/v1",
                   AGENTICOS_SMOKE_MODEL=mode, AGENTICOS_SMOKE_PHASE=phase,
                   AGENTICOS_SMOKE_CANCEL={"cancel": "1", "retry-cancel": "retry"}.get(mode, "0"),
                   AGENTICOS_SMOKE_KEY="", AGENTICOS_SMOKE_STREAM="0" if mode in ("buffered", "retry-json") else "1")
        with subprocess.Popen([executable], env=env) as process:
            try:
                return json.loads(wait_for(root / f"{phase}.json"))
            finally:
                if process.poll() is None:
                    process.terminate()
                process.wait(timeout=8)

    server.done.clear()
    report = launch("send")
    assert server.done.wait(5), mode
    if server.errors:
        raise server.errors[0]
    if mode == "interleaved":
        assert report["cleared"] and report["success"] and state["requests"] == 2
        assert report["tools"] == ["linux_uname"] * 2 and report["previews"] == 0
        assert report["entries"][-1]["text"] == "兩個呼叫均已核對"
        assert launch("restore")["entries"] == report["entries"]
        print("Mac App 兩組交錯參數、工具順序及還原通過", flush=True)
        return
    if mode in retry_cases:
        delays = successful.get(mode)
        assert report["cleared"] and not report["tools"], report
        assert state["requests"] == len(retry_cases[mode]) + int(delays is not None), (mode, state["requests"])
        assert report["previews"] == int(mode == "no-retry-preview")
        if delays is not None:
            assert report["success"] and report["entries"][-1]["text"] == "完成重試", report
            expected = dict(input=21, output=3, retries=len(delays), retryDelayMS=sum(delays))
            assert report["entries"][-1]["usage"] == [expected], report
            timing = report["entries"][-1]["timing"]
            assert timing["durationMS"] >= timing["retryWaitMS"] >= sum(delays) - 5 and "firstPreviewMS" not in timing
            assert launch("restore")["entries"] == report["entries"]
        else:
            assert not report["success"] and not report["entries"] and not (root / "conversation.json").exists(), report
            assert bool(report.get("error")) == (mode != "retry-cancel"), report
            if mode == "retry-cancel":
                assert json.loads((root / "retry.json").read_text()) == dict(attempt=1, http_status=503, delay_ms=5000)
                assert time.monotonic() - state["time"] < 3, "取消後仍然等待"
        print("Mac App 驗證通過", mode, state["requests"], "次請求", flush=True)
        return
    assert report["cleared"] and state["requests"] == (2 if mode == "tools" else 1), report
    assert report["tools"] == (["linux_uname"] if mode == "tools" else []), report
    if mode not in ("tools", "fallback", "buffered"):
        assert not report["success"] and not report["entries"], report
        assert bool(report.get("error")) == (mode != "cancel"), report
        assert not (root / "conversation.json").exists()
        had_preview = mode in ("cut", "incomplete", "failed", "done", "changed-text", "cancel")
        assert (root / "first-preview.txt").exists() == had_preview
    else:
        assert report["success"], report
        saved = json.loads((root / "conversation.json").read_text())
        assert report["entries"] == saved
        assert all("usage" not in entry and "timing" not in entry for entry in saved[:-1])
        timing = saved[-1]["timing"]
        assert timing["summaryMS"] == 0 and timing["durationMS"] >= timing["toolWaitMS"]
        expected = {
            "tools": [{"input": 50, "output": 10}, {"input": 100, "cached": 40, "output": 12, "reasoning": 3}],
            "buffered": [{"input": 50, "output": 11, "reasoning": 0}],
            "fallback": [{"input": 80, "cached": 0, "output": 21, "reasoning": 7}],
        }
        assert saved[-1]["usage"] == expected[mode], saved
        if mode == "tools":
            assert timing["toolWaitMS"] <= timing["firstPreviewMS"] <= timing["durationMS"] - 100
            assert [x["kind"] for x in saved] == ["user", "tool", "assistant"]
            assert saved[-1]["text"] == "已收到 Linux aarch64。" and report["previews"] > 0
            assert launch("restore")["entries"] == saved
        else:
            assert "firstPreviewMS" not in timing and timing["toolWaitMS"] == 0
            assert saved[-1]["text"] == "直接回覆" and report["previews"] == 0
    print("Mac App 驗證通過", mode, flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", type=Path, required=True)
    args = parser.parse_args()
    contents = args.app.resolve() / "Contents"
    if plistlib.loads((contents / "Info.plist").read_bytes())["CFBundleIdentifier"] != "dev.agenticos.apple.local-desktop-smoke":
        parser.error("請指定隔離的 local-desktop-smoke Debug App")
    with TemporaryDirectory() as folder, ThreadingHTTPServer(("127.0.0.1", 0), LocalModel) as server:
        server.cases, server.errors, server.done = {}, [], Event()
        thread = Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            for mode in ("tools", "cancel", "cut", "incomplete", "failed", "done", "changed-text",
                         "interleaved", "swapped-deltas", "changed-delta", "cut-delta", "invalid-delta",
                         "ambiguous-id", "bad-item-id", "conflicting-id", "conflicting-args", "redirect",
                         "mismatch", "changed-name", "changed-args", "bad-batch", "unfinished-tool", "fallback", "buffered", *retry_cases):
                verify(contents / "MacOS/AgenticOS", server, mode, Path(folder))
        finally:
            server.shutdown()
            thread.join()


if __name__ == "__main__":
    main()
