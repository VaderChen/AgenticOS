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

    def answer(self):
        assert self.path == "/v1/responses"
        req = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        mode = req["model"]
        state = self.server.cases[mode]
        state["requests"] += 1
        folder = state["root"]
        assert req["stream"] == (mode != "buffered") and req["store"] is False
        assert req["input"][0]["role"] == "user"
        assert any(t["name"] == "linux_uname" for t in req["tools"])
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
                   AGENTICOS_SMOKE_CANCEL="1" if mode == "cancel" else "0",
                   AGENTICOS_SMOKE_KEY="", AGENTICOS_SMOKE_STREAM="0" if mode == "buffered" else "1")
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
        assert all("usage" not in entry for entry in saved[:-1])
        expected = {
            "tools": [{"input": 50, "output": 10}, {"input": 100, "cached": 40, "output": 12, "reasoning": 3}],
            "buffered": [{"input": 50, "output": 11, "reasoning": 0}],
            "fallback": [{"input": 80, "cached": 0, "output": 21, "reasoning": 7}],
        }
        assert saved[-1]["usage"] == expected[mode], saved
        if mode == "tools":
            assert [x["kind"] for x in saved] == ["user", "tool", "assistant"]
            assert saved[-1]["text"] == "已收到 Linux aarch64。" and report["previews"] > 0
            assert launch("restore")["entries"] == saved
        else:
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
                         "mismatch", "changed-name", "changed-args", "bad-batch", "unfinished-tool", "fallback", "buffered"):
                verify(contents / "MacOS/AgenticOS", server, mode, Path(folder))
        finally:
            server.shutdown()
            thread.join()


if __name__ == "__main__":
    main()
