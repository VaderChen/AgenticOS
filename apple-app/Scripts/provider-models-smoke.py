"""在回環服務核對 Apple 選模、CLI 與標準輸入輸出 MCP，不使用真實金鑰。"""
import argparse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import subprocess
import sys
import threading
import uuid

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tests"))
from mcp_codex_interop_smoke import invoke
from smoke import wait_for_report

KEY = "local-smoke-secret"
TOOL = "apple_provider_models"
MODELS = ["qwen3:8b", "llama-3.2-3b", "gemma/4-12b", "qwen3:14b", "mistral-medium",
          "whisper-1", "text-embedding-3-small", "gpt-oss-20b", "llama-3.2-1b"]


class Service(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def reply(self, data, status=200, redirect=False, length=True):
        body = data if isinstance(data, bytes) else json.dumps(data).encode()
        self.send_response(status)
        if redirect:
            self.send_header("Location", "/unexpected/models")
        self.send_header("Content-Type", "application/json")
        if length:
            self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        try:
            self.wfile.write(body)
        except (BrokenPipeError, ConnectionResetError):
            pass

    def do_GET(self):
        self.server.requests.append((self.path, self.headers.get("Authorization")))
        mode = self.path.split("/")[1]
        if mode == "denied":
            return self.reply(dict(error=KEY), 401)
        if mode == "redirect":
            return self.reply({}, 302, True)
        if mode == "missing":
            return self.reply({}, 404)
        if mode == "invalid":
            return self.reply(dict(data=[dict(id="\n")]))
        if mode == "empty":
            return self.reply(dict(data=[]))
        if mode == "broken":
            return self.reply(b'{"data":[')
        if mode == "partial":
            return self.reply(dict(data=[dict(id="one")], has_more=True))
        if mode in ("exact", "exact-unknown"):
            return self.reply(b'{"data":[]}'.ljust(2 << 20), length=mode == "exact")
        if mode in ("big", "unknown-length"):
            return self.reply(b" " * (2 << 20) + b'{"data":[]}', length=mode == "big")
        if mode == "protected" and self.headers.get("Authorization") != "Bearer " + KEY:
            return self.reply({}, 403)
        ids = MODELS + ["", "two words", "qwen3:8b", "model\nname", "a" * 256]
        if mode == "changed":
            ids.append("qwen3:1b")
        rows = [dict(id=m, object="model", owned_by="local") for m in ids]
        self.reply(dict(object="list", data=rows + [None, {}, dict(id=0)]))

    def do_POST(self):
        req = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        self.server.turns.append((self.path, req["model"], self.headers.get("Authorization")))
        if len(self.server.turns) == 1:
            item = dict(type="function_call", id="fc1", call_id="call1", name="linux_uname",
                        arguments="{}", status="completed")
        elif req["input"][-1] == dict(type="function_call_output", call_id="call1", output="Linux aarch64"):
            item = dict(type="message", content=[dict(type="output_text", text="Linux aarch64 已確認")])
        else:
            return self.reply({}, 400)
        self.reply(dict(status="completed", output=[item]))


def check(binary, server, codex):
    base = f"http://127.0.0.1:{server.server_port}"
    env = dict(os.environ, AGENTICOS_PROVIDER_API_KEY=KEY)

    def cli(*args, ok=True, path="/protected/api/v1/", address=None, key=KEY):
        proc = subprocess.run([binary, "--provider-models", "--base-url", address or base + path, *args],
                              env=dict(env, AGENTICOS_PROVIDER_API_KEY=key), capture_output=True, text=True, timeout=20)
        assert KEY not in proc.stdout + proc.stderr
        body = json.loads(proc.stdout)
        assert (proc.returncode == 0) == ok and ("error" in body) != ok, (proc.returncode, body)
        return body

    ids = sorted(MODELS)
    assert cli() == dict(total=len(ids), matched=len(ids), data=[dict(id=m) for m in ids], next_cursor=None)
    assert server.requests == [("/protected/api/v1/models", "Bearer " + KEY)]
    assert cli("--query", "no_match", key="", path="/v1")["matched"] == 0
    assert server.requests[-1] == ("/v1/models", None)
    assert cli(path="/empty")["total"] == 0
    for mode in ("exact", "exact-unknown"):
        assert cli(path="/" + mode)["total"] == 0
    page = cli("--query", "QwEn", "--limit", "1")
    assert page["matched"] == 2 and page["data"] == [dict(id="qwen3:14b")]
    marker = page["next_cursor"]
    last = cli("--query", "QwEn", "--cursor", marker)
    assert last["data"] == [dict(id="qwen3:8b")] and last["next_cursor"] is None
    cli("--query", "QwEn", "--cursor", marker, path="/changed", ok=False)
    cli("--query", "llama", "--cursor", marker, ok=False)
    for mode in ["denied", "redirect", "missing", "broken", "invalid", "partial", "big", "unknown-length"]:
        cli(path="/" + mode, ok=False)
    assert not any("unexpected" in path for path, _ in server.requests)
    sent = len(server.requests)
    for address in [base + "/v1?a=b", base + "/v1#bad", "http://user:pass@localhost/v1", "http://example.invalid/v1"]:
        cli(address=address, ok=False)
    cli(key="a\nb", ok=False)
    for args in [["--limit", "0"], ["--limit", "101"], ["--limit", "1", "--limit", "2"],
                 ["--query", "a" * 257], ["--cursor", "-2.foo"], ["--cursor", "1.invalid"], ["--api-key", "bad"]]:
        cli(*args, ok=False)
    assert len(server.requests) == sent
    print("模型清單去重、篩選、續頁、清單變更、網址與金鑰檢查、拒絕轉址、內容及長度限制通過。")
    calls = [("initialize", dict(protocolVersion="2025-11-25")), ("tools/list", {})]
    for args in [dict(query="QwEn", limit=1), dict(query="QwEn", cursor=marker),
                 dict(base_url=base + "/unexpected"), dict(api_key="other"), dict(limit=True),
                 dict(limit=1.2), dict(query=12), dict(cursor=None), dict(query="QwEn", limit=1)]:
        calls.append(("tools/call", dict(name=TOOL, arguments=args)))
    payload = "".join(json.dumps(dict(jsonrpc="2.0", method=name, params=params, id=n)) + "\n"
                      for n, (name, params) in enumerate(calls))
    command = [binary, "--provider-mcp", "--base-url", base + "/protected/api/v1"]
    out = subprocess.run(command, env=env, input=payload, text=True, check=True, timeout=20, capture_output=True)
    assert KEY not in out.stdout + out.stderr
    results = [json.loads(line)["result"] for line in out.stdout.splitlines()]
    tool, = results[1]["tools"]
    assert tool["name"] == TOOL and tool["annotations"]["readOnlyHint"] and tool["annotations"]["openWorldHint"]
    assert set(tool["inputSchema"]["properties"]) == {"query", "cursor", "limit"}
    assert results[2]["structuredContent"] == results[-1]["structuredContent"] == page
    assert results[3]["structuredContent"] == last
    assert all(r["isError"] for r in results[4:-1]) and len(server.requests) == sent + 3
    assert not server.turns
    print("獨立 MCP 工具和 CLI 結果一致，錯誤參數不發出請求，工具端不能換網址或金鑰。")
    if codex:
        actual = invoke(binary, ["--provider-mcp", "--base-url", base + "/v1"], TOOL, dict(query="QwEn", limit=1))
        assert actual["structuredContent"] == page and not server.turns
        print("Codex App Server 實際列舉與呼叫通過，結果和 CLI 一致，未向模型提問。")


def conversation(binary, server, root):
    token = str(uuid.uuid4()).upper()
    directory = root / token
    env = dict(os.environ, AGENTICOS_SMOKE_ID=token, AGENTICOS_SMOKE_ROOT=str(root),
               AGENTICOS_SMOKE_API=f"http://127.0.0.1:{server.server_port}/protected/v1",
               AGENTICOS_SMOKE_MODEL="llama-3.2-3b", AGENTICOS_SMOKE_MODEL_SEARCH="QWEN3:8",
               AGENTICOS_SMOKE_KEY=KEY, AGENTICOS_SMOKE_STREAM="0")
    reports = []
    for phase in ("send", "restore"):
        with subprocess.Popen([binary], env=dict(env, AGENTICOS_SMOKE_PHASE=phase)) as proc:
            try:
                reports.append(wait_for_report(directory / (phase + ".json"), proc))
            finally:
                if proc.poll() is None:
                    proc.terminate()
                proc.wait(timeout=10)
    send, restore = reports
    assert send["success"] and restore["success"] and send["entries"] == restore["entries"]
    assert send["entries"][-1]["text"] == "Linux aarch64 已確認"
    assert server.turns == [("/protected/v1/responses", "qwen3:8b", "Bearer " + KEY)] * 2
    assert not any(KEY in f.read_text() for f in directory.glob("*.json"))
    assert all((directory / file).stat().st_size > 3000 for file in ["models.png", "filtered.png"])
    print("本機 App 搜尋選模、兩輪 Responses 工具往返、實際 Linux 架構查詢與重啟還原通過。")
    print(directory)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path, help="Mac App 內的 AgenticOS 執行檔")
    parser.add_argument("--codex", action="store_true", help="另以獨立 Codex App Server 呼叫")
    parser.add_argument("--app-root", type=Path, help="另啟動獨立 Debug App 對話，保存檢查結果與截圖")
    args = parser.parse_args()
    binary = args.binary.resolve(strict=True)
    with ThreadingHTTPServer(("127.0.0.1", 0), Service) as server:
        server.requests, server.turns = [], []
        worker = threading.Thread(target=server.serve_forever, daemon=True)
        worker.start()
        try:
            check(binary, server, args.codex)
            if args.app_root:
                conversation(binary, server, args.app_root.resolve())
        finally:
            server.shutdown()
            worker.join(timeout=5)


if __name__ == "__main__":
    main()
