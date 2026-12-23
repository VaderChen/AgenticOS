"""以相同的跨來源紀錄核對本地 CLI、工具搜尋、一般與按需 MCP。"""
import json
import os
import subprocess
import sys
import tempfile

tool = "tool_profile"
page = {"total":70,"offset":0,"entries":[
    {"namespace":"desktop","name":"open_app","status":"returned","duration_ms":390,"file_path":"private"},
    {"namespace":"desktop","name":"open_app","status":"failed","duration_ms":0},
    {"namespace":"desktop","name":"open_app","status":"not_dispatched","duration_ms":1000},
    {"namespace":"cli","tool":"open_app","execution_state":"outcome_unknown","result_ref":"private"},
    {"method":"item/completed","params":{"item":{"type":"mcpToolCall","server":"reports",
        "tool":"read","status":"completed","durationMs":25,"arguments":{"value":"private"}}}},
    {"choices":[{"message":{"tool_calls":[{"type":"function","function":{"name":"read","arguments":"private"}}]}}]}
]}
text = json.dumps(page)
with tempfile.TemporaryDirectory() as home:
    def call(args, body=""):
        p = subprocess.run([sys.argv[1], *args], input=body.encode(), capture_output=True,
                           env={"HOME":home, "PATH":os.environ["PATH"]}, timeout=18)
        assert not p.returncode, (args[0],p.stderr[:256])
        return p.stdout.decode()

    raw = call(["--tool-profile","-"],text)
    report = json.loads(raw)
    assert "private" not in raw and report["partial"]
    assert report["total"] == 6 and report["tool_count"] == 4
    assert report["p50_ms"] == 25 and report["p95_ms"] == 390
    assert report["duration_sum_ms"] == 415 and report["timed"] == 3
    assert report["tools"][0]["p50_ms"] == 0 and report["tools"][0]["status_counts"]["failed"] == 1
    assert report["tools"][1]["server"] == "reports" and report["tools"][2]["timed"] == 0
    assert report["status_counts"]["requested"] == 1
    for query in ["app:development.tool-profile","工具效能","tool latency","工具效能比較","tool latency regression","Codex JSONL","LocalAI SSE"]:
        result = json.loads(call(["--find-tools",query,"--limit","1","--json"]))
        assert result["matches"][0]["tool"]["name"] == tool, query
    assert json.loads(call(["--local-tool",tool],json.dumps(dict(request=text)))) == report
    page["rank_by"] = "failures"
    page["entries"].extend([dict(name="fast_failure",status="failed")] * 2)
    text = json.dumps(page)
    report = json.loads(call(["--tool-profile","-"],text))
    assert report["rank_by"] == "failures" and report["tools"][0]["name"] == "fast_failure"
    assert report["tools"][0]["p95_ms"] is None
    assert json.loads(call(["--local-tool",tool],json.dumps(dict(request=text)))) == report
    cases = [(text,report)]
    def event(status, turn, ms=None):
        item = dict(type="mcpToolCall",id="private",server="files",tool="open",status=status,
                    durationMs=ms,arguments=dict(secret="private"))
        return json.dumps(dict(method="item/started" if status=="inProgress" else "item/completed",
                               params=dict(threadId="private",turnId=turn,item=item)))
    pending = event("inProgress","2")
    done = event("completed","1",16)
    codex = "\n".join([event("inProgress","1"),pending,done,done])
    def chunk(parts, finish=None):
        choice = dict(index=0,delta=dict(tool_calls=parts),finish_reason=finish)
        return "data: "+json.dumps(dict(id="private",choices=[choice]))
    initial = [dict(index=i,id=str(i),function=dict(name="read")) for i in range(2)]
    more = [dict(index=i,function=dict(arguments="private")) for i in (1,0)]
    local = "\r\n\r\n".join([chunk(initial),chunk(more,"tool_calls"),"data: [DONE]"])
    for source,stream in [("localai_sse",local),("codex_jsonl",codex)]:
        raw = call(["--tool-profile","-"],stream)
        assert "private" not in raw
        direct = json.loads(raw)
        assert direct["total"] == 2 and direct["stream"]["source"] == source
        if source=="codex_jsonl":
            assert direct["partial"] and direct["duration_sum_ms"]==16 and direct["timed"]==1
            assert direct["status_counts"]=={"running":1,"returned":1}
        else:
            assert not direct["partial"] and direct["p95_ms"] is None
            assert direct["status_counts"]=={"requested":2}
        text = json.dumps(dict(stream=stream,rank_by="calls"))
        report = dict(direct,rank_by="calls")
        assert json.loads(call(["--tool-profile","-"],text)) == report
        assert json.loads(call(["--local-tool",tool],json.dumps(dict(request=text)))) == report
        cases.append((text,report))
    # 同名但來自不同伺服器的工具不能合併，也不能把沒計時的要求當成零。
    before = event("completed","1",4)
    for baseline, current, rank in [
        (before, codex, "p95"), (local, local, "calls"),
        (json.loads(before), done.replace('"files"', '"storage"'), "duration")
    ]:
        text = json.dumps(dict(baseline=baseline,stream=current,rank_by=rank))
        raw = call(["--tool-profile","-"],text)
        assert "private" not in raw and "secret" not in raw
        report = json.loads(raw)
        assert report["format"] == "agenticos.tool-comparison.v1"
        if rank == "p95":
            assert report["both"] == 1 and report["partial"] and not report["baseline_partial"]
            assert report["delta"]["p95_ms"] == 12 and report["tools"][0]["delta"]["total"] == 1
        elif rank == "calls":
            assert report["delta"]["p95_ms"] is None and report["current"]["timed"] == 0
            assert report["current_stream"]["source"] == "localai_sse"
        else:
            assert report["both"] == 0 and report["current_only"] == report["baseline_only"] == 1
        assert json.loads(call(["--local-tool",tool],json.dumps(dict(request=text)))) == report
        cases.append((text,report))
    for text,report in cases:
        for deferred in (False, True):
            params = dict(name=tool, arguments=dict(request=text))
            if deferred:
                params = dict(name="agenticos.call", arguments=params)
            requests = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                        dict(method="notifications/initialized"),
                        dict(id=2, method="tools/call", params=params)]
            body = "".join(json.dumps(dict(jsonrpc="2.0", **r))+"\n" for r in requests)
            args = ["--mcp","--allow",tool] + (["--defer-tools"] if deferred else [])
            result = json.loads(call(args,body).splitlines()[-1])["result"]
            assert result["structuredContent"] == report
print("工具效能的 JSON、Codex JSONL、LocalAI SSE、CLI、搜尋、本機工具、一般與按需 MCP 測試通過")
