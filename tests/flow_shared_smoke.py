"""測試共用輸入與逐筆資料的邊界，適用於主程式與 Mac 本機計算入口。"""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

entry = "desktop.calculate_flow"
allow = entry + ",percentage_calc"
private = "不得顯示_未使用的設定"


def ref(source, path):
    return {"from": source, "pointer": path}


def quote():
    return {
        "batch": {"pointer": "/items", "id": "/id", "shared": "/rates",
                  "shared_schema": {"type": "object", "required": ["rate"],
                                    "properties": {"rate": {"type": "string", "minLength": 1}}}},
        "input_schema": {"type": "object", "required": ["amount"]},
        "inputs": {"rates": {"rate": "8", "extra": private},
                   "items": [{"id": "A", "amount": "100"}, {"id": "B", "amount": "250"}]},
        "calls": [{"name": "percentage_calc", "arguments": {"request": {
            "json": {"mode": "adjust", "a": None, "b": None},
            "bindings": {"/a": ref("inputs", "/amount"), "/b": ref("shared", "/rate")}}}}],
        "outputs": {"total": ref(0, "/value")}
    }


expected = [dict(index=0, id="A", result=dict(total="108.00")),
            dict(index=1, id="B", result=dict(total="270.00"))]


def verify(binary):
    def send(*args, data):
        text = data if isinstance(data, str) else json.dumps(data, ensure_ascii=False)
        p = subprocess.run([binary, *args], text=True, capture_output=True, input=text, timeout=20)
        assert p.returncode == 0 and private not in p.stdout + p.stderr, p.stderr[:110]
        return p.stdout

    def run(mode, request, *args):
        return json.loads(send("--local-tool", mode, *args, data=request))

    request = quote()
    complete = run("--calculate-flow", request)
    plan = run("--plan-flow", request)
    assert complete["result"] == expected
    assert plan["plan"][0]["shared"] and plan["plan"][0]["deferred"] == 0
    assert plan["max_calls"] == 2 and not plan["completed"] and "result" not in plan
    assert complete["batch"] == {"rows": 2, "completed": 2, "shared": True}
    with tempfile.TemporaryDirectory() as tmp:
        template = Path(tmp) / "批次報價.json"
        template.write_text(json.dumps({k: v for k, v in request.items() if k != "inputs"}))
        values = dict(request["inputs"], calls=[], shared={}, batch=None, row_indices=[1])
        assert run("--calculate-flow", values, "--template", template) == complete
        assert run("--plan-flow", values, "--template", template) == plan

    for deferred in (False, True):
        options = ["--mcp", "--allow", allow]
        tool = dict(name=entry, arguments=dict(request=json.dumps(request)))
        if deferred:
            options.append("--defer-tools")
            tool = dict(name="agenticos.call", arguments=tool)
        calls = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                 dict(method="notifications/initialized"), dict(id=2, method="tools/call", params=tool),
                 dict(id=3, method="agenticos/planFlow", params=request),
                 dict(id=4, method="agenticos/calculateFlow", params=request)]
        wire = "".join(json.dumps(dict(jsonrpc="2.0", **row)) + "\n" for row in calls)
        replies = {r["id"]: r["result"] for r in map(json.loads, send(*options, data=wire).splitlines()) if "id" in r}
        cap = replies[1]["capabilities"]["experimental"]["agenticos/calculateFlow"]["batch"]["shared"]
        assert cap["field"] == cap["from"] == "shared" and cap["disjointFromRows"] and cap["readOnly"]
        assert not replies[2]["isError"] and replies[2]["structuredContent"] == complete == replies[4]
        assert replies[3] == plan
    print("共用設定、分離範本、CLI、標準與按需 MCP、流程預檢及執行結果一致")


if __name__ == "__main__":
    verify(sys.argv[1])
