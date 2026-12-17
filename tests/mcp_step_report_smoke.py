"""核對單筆轉換預檢與實際調用時的錯誤，並在同一條連線修正重試。"""
import json
import subprocess
import sys

secret = "不可回傳的自訂名稱"
bad = [{"op": "select"}, {"op": "sha256"}, {"op": secret}]
valid = [{"op": "select", "pointer": "/text"}]
args = {"mode": "compact", "text": "[ 1, 2 ]"}
calls = [
    ("json_tools", {"mode": "compact", secret: "x"}, bad),
    ("json_tools", args, bad),
    ("json_tools", args, []),
    ("json_tools", args, [{"op": "lines", "contains": "x"*4096}]),
    ("desktop.local_time", {}, valid),
    ("calculate", {}, bad),
    ("json_tools", args, valid),
]
for parallel in (False, True):
    requests = [{"id": 0, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
                {"method": "notifications/initialized"}]
    for check in (True, False):
        for name, arguments, steps in calls:
            spec = dict(name=name, arguments=arguments, steps=steps, check_only=check)
            requests.append(dict(id=len(requests), method="tools/call",
                                 params=dict(name="agenticos.call", arguments=spec)))
    data = "".join(json.dumps(dict(r, jsonrpc="2.0"))+"\n" for r in requests)
    cmd = [sys.argv[1], "--mcp", "--allow", "json_tools,desktop.local_time,calculate",
           "--deny", "calculate", "--defer-tools"]
    raw = subprocess.check_output(cmd+(["--parallel-queries"] if parallel else []),
                                  text=True, input=data, timeout=15)
    assert secret not in raw
    replies = {r["id"]: r["result"] for r in map(json.loads, raw.splitlines())}
    for start in (2, 2+len(calls)):
        rows = [replies[start+i] for i in range(len(calls))]
        assert all(r["isError"] for r in rows[:-1])
        for r in rows[:5]:
            s = r["structuredContent"]
            assert not s["dispatched"] and s["execution_state"] == "not_dispatched"
            assert json.loads(r["content"][0]["text"]) == s
        mixed, steps, empty, large, unsupported = [r["structuredContent"] for r in rows[:5]]
        assert mixed["error"] == "invalid_tool_arguments"
        assert mixed["argument_issues"]["missing"] == ["text"]
        assert mixed["step_issues"] == steps["step_issues"]
        assert steps["step_issues"]["indexes"] == [0, 2]
        assert steps["step_issues"]["details"][0]["field"] == "pointer"
        assert empty["step_issues"]["reason"] == "step_count"
        assert large["step_issues"]["reason"] == "too_large"
        assert unsupported["error"] == "unsupported_steps"
        assert "structuredContent" not in rows[5]
        assert not rows[6]["isError"]
    assert replies[8]["structuredContent"]["steps_checked"] == 1
    assert replies[15]["structuredContent"]["text"] == "[1,2]"
print("單筆預檢、步驟與參數混合錯誤、拒絕清單、修正重試及平行模式通過")
