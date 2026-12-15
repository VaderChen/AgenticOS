"""用同一條 MCP 連線依診斷修正參數，核對授權與進度通知。"""
import json
from pathlib import Path
import subprocess
import tempfile
import sys

binary = sys.argv[1]
secret = "private-input-不應出現在回應"


def run(deferred, parallel):
    args = [binary, "--mcp", "--allow", "uuid_generate,calculate", "--deny", "calculate"]
    if deferred:
        args.append("--defer-tools")
    if parallel:
        args.append("--parallel-queries")
    with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as server:
        def send(**message):
            print(json.dumps(dict(jsonrpc="2.0", **message)), file=server.stdin, flush=True)

        def receive():
            line = server.stdout.readline()
            assert line and secret not in line, line
            return json.loads(line)

        send(id=0, method="initialize", params={"protocolVersion": "2025-11-25"})
        assert "serverInfo" in receive()["result"]
        send(method="notifications/initialized")

        def invoke(rid, name, arguments):
            target = dict(name=name, arguments=arguments)
            if deferred:
                target = dict(name="agenticos.call", arguments=target)
            target["_meta"] = dict(progressToken=rid)
            send(id=rid, method="tools/call", params=target)
            progress = []
            reply = receive()
            while reply.get("method") == "notifications/progress":
                assert reply["params"]["progressToken"] == rid
                progress.append(reply["params"]["progress"])
                reply = receive()
            assert reply["id"] == rid
            result = reply["result"]
            assert progress == ([] if result["isError"] else [0, 1]), reply
            if "structuredContent" in result:
                assert json.loads(result["content"][0]["text"]) == result["structuredContent"]
            return result

        wrong = {"version": secret, "count": 2, secret: {"extra": True}}
        result = invoke(1, "uuid_generate", wrong)
        assert result["isError"]
        error = result["structuredContent"]
        assert error["error"] == "invalid_tool_arguments" and error["tool"] == "uuid_generate"
        assert not error["dispatched"] and error["execution_state"] == "not_dispatched"
        issues = error["argument_issues"]
        assert issues == dict(missing=["format"], non_string=["count"], unexpected_count=1,
                              invalid_choices={"version": ["v4", "v7"]}, expected_object=False)
        schema = error["inputSchema"]
        fixed = {"count": str(wrong["count"]), "version": issues["invalid_choices"]["version"][0],
                 "format": schema["properties"]["format"]["enum"][0]}
        assert set(fixed) == set(schema["required"])
        good = invoke(2, "uuid_generate", fixed)
        assert not good["isError"] and len(good["structuredContent"]["values"]) == 2
        for rid, name in enumerate(["calculate", "cli.calculate", "unknown_agenticos_tool"], 3):
            denied = invoke(rid, name, wrong)
            assert denied["isError"] and "structuredContent" not in denied
        bad = invoke(6, "uuid_generate", [secret])
        assert bad["isError"] and bad["structuredContent"]["argument_issues"]["expected_object"]
        server.stdin.close()
        assert server.wait(timeout=10) == 0


for deferred in (False, True):
    for parallel in (False, True):
        run(deferred, parallel)
print("直接、按需、循序及並行 MCP 的參數診斷、修正重送、權限與進度均通過")

# 以相同的有效建立請求驗證預檢不寫入，正式呼叫才產生檔案。
with tempfile.TemporaryDirectory() as root:
    path = Path(root) / "草稿.md"
    payload = json.dumps({"path": str(path), "request": json.dumps({"text": "草稿"})})
    base = [binary, "--local-tool"]
    checked = subprocess.check_output([*base, "--check", "cli.document_create", "-"],
                                      input=payload, text=True, timeout=10)
    assert json.loads(checked) == dict(tool="document_create", schema_valid=True,
                                      execution_state="not_dispatched", dispatched=False)
    assert not path.exists()
    bad = subprocess.run([*base, "--check", "document_create", json.dumps({"request": secret})],
                         text=True, capture_output=True, timeout=10)
    assert bad.returncode != 0 and not bad.stdout and secret not in bad.stderr
    assert json.loads(bad.stderr)["argument_issues"]["missing"] == ["path"]
    assert not path.exists()
    created = subprocess.check_output([*base, "document_create", payload], text=True, timeout=10)
    assert json.loads(created)["saved"] and path.read_text() == "草稿"
print("CLI 預檢不寫入，正式調用才建立測試文件")
