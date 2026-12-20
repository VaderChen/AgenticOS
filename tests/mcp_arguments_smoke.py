"""用同一條 MCP 連線依診斷修正參數，核對授權與進度通知。"""
import json
from pathlib import Path
import subprocess
import tempfile
import sys

binary = sys.argv[1]
secret = "private-input-不應出現在回應"


def run(deferred, parallel):
    args = [binary, "--mcp", "--allow", "uuid_generate,calculate,workday_calc", "--deny", "calculate"]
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
        typo = invoke(7, "uuid_generate", dict(fixed, version=" V4 ", format="STAN_DARD"))
        suggestions = typo["structuredContent"]["argument_issues"]["suggested_choices"]
        assert suggestions == {"version": "v4", "format": "standard"}
        assert not typo["structuredContent"]["dispatched"]
        assert not invoke(8, "uuid_generate", dict(fixed, **suggestions))["isError"]
        for rid, (raw, reason) in enumerate([
            ('{\n"'+secret+'":}', "invalid_syntax"),
            ("[]", "expected_object"),
            (json.dumps(json.dumps({"key":secret})), "string_instead_of_object")
        ], 9):
            rejected = invoke(rid, "workday_calc", {"request":raw})
            assert rejected["isError"] and secret not in str(rejected)
            error = rejected["structuredContent"]
            detail = error["argument_issues"]["invalid_json"]["request"]
            assert detail["reason"] == reason and not error["dispatched"]
            assert error["inputSchema"]["properties"]["request"]["type"] == "string"
            if reason == "invalid_syntax":
                assert detail["line"] == 2 and detail["column"] > 1
        # 同一個鍵可用不同逸出寫法，位置指向第二個鍵的結尾，欄位以 UTF-8 位元組計。
        prefix = '"'+secret+'":1,"'+secret[:-1]+'\\u%04x"' % ord(secret[-1])
        duplicate = '{"items":[{\n'+prefix+':2}]}'
        result = invoke(13, "workday_calc", {"request":duplicate})
        assert result["isError"] and secret not in str(result)
        diagnostic = result["structuredContent"]
        assert not diagnostic["dispatched"]
        assert diagnostic["argument_issues"]["invalid_json"]["request"] == dict(
            reason="duplicate_key", line=2, column=len(prefix.encode())), diagnostic
        corrected = invoke(12, "workday_calc", {"request":json.dumps({"start":"2024-02-28","offset":2})})
        assert "2024-03-01" in str(corrected["structuredContent"])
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
    calls = [dict(name="document_create", arguments=json.loads(payload))] * 2
    report = subprocess.check_output([*base, "--check-batch", "--allow", "document_create"],
                                     input=json.dumps(dict(calls=calls)), text=True, timeout=10)
    assert json.loads(report)["valid_count"] == 2 and not path.exists()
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
    broken = json.dumps(dict(path=str(path), request='{"text":"'+secret+'"'))
    bad = subprocess.run([*base,"--check","document_create","-"], input=broken,
                         text=True,capture_output=True,timeout=10)
    assert bad.returncode and not bad.stdout and secret not in bad.stderr
    assert json.loads(bad.stderr)["argument_issues"]["invalid_json"]["request"]["line"] == 1
    assert not path.exists()
    repeated = json.dumps(dict(path=str(path),request='{"text":"'+secret+'","text":"other"}'))
    for flags in (["--check"], []):
        bad = subprocess.run([*base,*flags,"document_create","-"], input=repeated,
                             text=True,capture_output=True,timeout=10)
        assert bad.returncode and not bad.stdout and secret not in bad.stderr
        assert json.loads(bad.stderr)["argument_issues"]["invalid_json"]["request"]["reason"] == "duplicate_key"
        assert not path.exists()
    created = subprocess.check_output([*base, "document_create", payload], text=True, timeout=10)
    assert json.loads(created)["saved"] and path.read_text() == "草稿"
print("CLI 預檢不寫入，正式調用才建立測試文件")

# 用同一個工作階段確認預檢不會寫檔，也不會發出執行中的進度通知。
for parallel in (False, True):
    with tempfile.TemporaryDirectory() as root:
        path = Path(root) / "預檢.md"
        target = dict(name="document_create", arguments={"path":str(path),"request":json.dumps({"text":"預檢"})})
        options = [binary, "--mcp", "--defer-tools", "--allow", "document_create,json_tools,calculate", "--deny", "calculate"]
        if parallel:
            options.append("--parallel-queries")
        with subprocess.Popen(options, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as server:
            def request(method, rid, **params):
                msg = dict(jsonrpc="2.0", method=method, params=params)
                if rid is not None:
                    msg["id"] = rid
                print(json.dumps(msg), file=server.stdin, flush=True)
                if rid is None:
                    return
                reply = json.loads(server.stdout.readline())
                assert reply["id"] == rid and secret not in str(reply), reply
                return reply

            request("initialize", 0, protocolVersion="2025-11-25")
            request("notifications/initialized", None)
            tools = request("tools/list", 1)["result"]["tools"]
            wrapper = next(t for t in tools if t["name"] == "agenticos.call")
            assert wrapper["inputSchema"]["properties"]["check_only"]["type"] == "boolean"

            def check(rid, **args):
                return request("tools/call", rid, name="agenticos.call", arguments=dict(check_only=True, **args),
                               _meta={"progressToken":rid})["result"]

            report = request("agenticos/checkTools", 90, calls=[
                target, dict(name="calculate", arguments={}),
                dict(name="document_create", arguments=dict(path=str(path), request='{"text":1,"text":2}')),
                target], _meta={"progressToken":90})["result"]
            assert report["valid_count"] == 2 and not report["dispatched"] and not path.exists()
            assert report["results"][1]["error"] == "unavailable"
            assert report["results"][2]["argument_issues"]["invalid_json"]["request"]["reason"] == "duplicate_key"
            assert check(2, **target)["structuredContent"] == dict(tool="document_create", schema_valid=True,
                                                                execution_state="not_dispatched", dispatched=False)
            for rid, wrong in enumerate(["null", '{"text":"'+secret+'"',json.dumps("{}")], 20):
                result=check(rid,name="document_create",arguments=dict(path=str(path),request=wrong))
                assert result["isError"] and not result["structuredContent"]["dispatched"]
                assert "request" in result["structuredContent"]["argument_issues"]["invalid_json"]
                assert not path.exists()
            duplicate=check(26,name="document_create",arguments=dict(path=str(path),request='{"text":1,"text":2}'))
            assert duplicate["structuredContent"]["argument_issues"]["invalid_json"]["request"]["reason"]=="duplicate_key"
            assert not path.exists()
            assert check(27,name="json_tools",arguments={"mode":"compact","text":'{"x":1,"x":2}'})["structuredContent"]["schema_valid"]
            assert check(3, **target, steps=[{"op":"sha256"}])["isError"]
            assert check(4, name="calculate", arguments={"expression":"2+2"})["isError"]
            pipeline = dict(name="json_tools", arguments={"mode":"compact","text":secret})
            assert check(5, **pipeline, steps=[{"op":"select","pointer":"/text"},{"op":"sha256"}])["structuredContent"]["steps_checked"] == 2
            assert check(6, **pipeline, steps=[{"op":"unknown"}])["isError"]
            failure = check(7, name="json_tools", arguments={"mode":"SORT","text":secret})
            assert failure["structuredContent"]["argument_issues"]["suggested_choices"] == {"mode":"sort"}
            for rid, flag in enumerate(["true",1,None], 8):
                assert request("tools/call", rid, name="agenticos.call", arguments=dict(target, check_only=flag))["result"]["isError"]
            assert request("tools/call", 11, name="agenticos.call", arguments=target, check_only=True)["error"]["code"] == -32602
            assert not path.exists()
            guard = [dict(pointer="/bytes", gt=0)]
            assert request("tools/call", 28, name="agenticos.call", arguments=target, expect=guard)["error"]["code"] == -32602
            for rid, extra in enumerate([{}, dict(check_only=False)], 29):
                denied = request("tools/call", rid, name="agenticos.call", arguments=dict(target, expect=guard, **extra))
                assert denied["result"]["isError"]
            unsupported = check(31, **target, expect=guard)["structuredContent"]
            assert not unsupported["dispatched"] and unsupported["value_check"]["status"] == "unsupported"
            assert not path.exists()
            assert request("tools/call", 12, name="agenticos.call", arguments=dict(target,check_only=False))["result"]["structuredContent"]["saved"]
            assert path.read_text() == "預檢"
            server.stdin.close()
            assert server.wait(timeout=10) == 0
print("按需 MCP 預檢、轉換步驟、拼法建議、誤放旗標與正式寫入通過")
