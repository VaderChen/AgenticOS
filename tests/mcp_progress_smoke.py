"""比對直接與按需調用的進度、失敗步驟及結果，檢查通知不含檔名和正文。"""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile

binary = sys.argv[1]


def check(path, deferred):
    reqs = [
        dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/list", params={"_meta": {"progressToken": 0}}),
    ]

    def call(rid, token, name, arguments, **extra):
        params = dict(name=name, arguments=arguments, **extra)
        if deferred and name != "agenticos.search":
            params = dict(name="agenticos.call", arguments=params)
        if token is not None:
            params["_meta"] = dict(progressToken=token)
        reqs.append(dict(id=rid, method="tools/call", params=params))

    args = dict(mode="sort", text='{"secret":"private_body","number":1}')
    call(3, None, "json_tools", args)
    call(4, "first", "json_tools", args)
    call(5, -2, "host_file_sha256", dict(path=str(path)))
    call(6, "err", "host_file_sha256", dict(path=str(path)+".missing"))
    call(7, False, "json_tools", args)
    call(8, "no-access", "uuid_generate", dict(version="4", count="1", format="simple"))
    if deferred:
        call(9, "search", "agenticos.search", dict(query="json_tools"))
        steps = [dict(op="select", pointer="/text"), dict(op="json", mode="compact"), dict(op="sha256")]
        call(10, "stages", "json_tools", args, steps=steps)
        call(11, 42, "json_tools", args, steps=steps[:1]+[dict(op="select", pointer="/absent")])
    raw = "".join(json.dumps(dict(jsonrpc="2.0", **req))+"\n" for req in reqs)
    command = [binary, "--mcp", "--allow", "host_file_sha256,json_tools"]
    if deferred:
        command.append("--defer-tools")
    out = subprocess.check_output(command, input=raw, text=True, timeout=30)
    messages, results = [], {}
    for line in out.splitlines():
        obj = json.loads(line)
        if "method" in obj:
            assert "id" not in obj and obj["method"] == "notifications/progress"
            assert path.name not in line and "private_body" not in line
            messages.append(obj["params"])
            continue
        rid = obj["id"]
        assert rid not in results
        results[rid] = obj
        token = {2:0, 4:"first", 5:-2, 6:"err", 9:"search", 10:"stages", 11:42}.get(rid)
        if token is None:
            assert not messages
            continue
        total = {10:4, 11:3}.get(rid, 1)
        assert all(m["progressToken"] == token and m["total"] == total and m["message"] for m in messages)
        values = [m["progress"] for m in messages]
        if rid == 5:
            assert len(values) > 2 and values[0] == 0 and values[-1] == 1
            assert all(x < y for x, y in zip(values, values[1:]))
            assert values[1] == 65536/path.stat().st_size
        else:
            assert values == list(range({6:1, 11:3}.get(rid, total+1))), (rid, values)
        messages.clear()
    assert not messages and len(results) == len(reqs)-1
    assert results[3]["result"] == results[4]["result"]
    digest = hashlib.sha256(path.read_bytes()).hexdigest()
    assert results[5]["result"]["structuredContent"]["stdout"].strip() == digest
    assert results[6]["result"]["isError"] and results[8]["result"]["isError"]
    assert results[7]["error"]["code"] == -32602
    if deferred:
        assert not results[10]["result"]["isError"]
        assert results[11]["result"]["isError"]
    print("按需" if deferred else "直接", "進度、校驗、失敗狀態及通知內容通過")


with tempfile.TemporaryDirectory() as root:
    source = Path(root)/"private_filename.bin"
    source.write_bytes(bytes(range(256))*16384)
    check(source, False)
    check(source, True)
