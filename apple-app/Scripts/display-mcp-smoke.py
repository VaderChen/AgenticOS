"""僅傳入已編譯的 inference-budget-smoke 測試程式，使用各程序獨立的暫存偏好。"""
import json
import subprocess
import sys


def run(writable):
    read, write = "apple_display_settings", "apple_set_display"
    messages = [
        {"id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
        {"method": "notifications/initialized"},
        {"id": "catalog", "method": "tools/list"},
    ]

    def call(index, name, **args):
        messages.append({"id": index, "method": "tools/call", "params": {"name": name, "arguments": args}})

    call(2, read)
    call(3, write, refresh="limit30", scaling="pixel")
    call(4, write, refresh="limit60", scaling="bad")
    call(5, read)
    call(6, write, refresh="keep", scaling="smooth")
    call(7, write, refresh="display", scaling="keep", extra="unexpected")
    call(8, read)
    call(9, write, refresh="keep", scaling="antialias")
    call(10, write, refresh="limit60", scaling="keep")
    call(11, read)
    call(12, write, refresh="keep", scaling="pixel")
    cmd = [sys.argv[1], "--test-display-mcp"]
    if writable:
        cmd.append("--allow-write")
    payload = "".join(json.dumps(dict(jsonrpc="2.0", **item)) + "\n" for item in messages)
    output = subprocess.check_output(cmd, input=payload, text=True, timeout=10)
    results = {item["id"]: item for item in map(json.loads, output.splitlines())}
    assert len(results) == len(messages)-1
    assert results[1]["result"]["protocolVersion"] == "2025-11-25"
    tools = results["catalog"]["result"]["tools"]
    assert [tool["name"] for tool in tools] == ([read, write] if writable else [read])
    assert tools[0]["annotations"]["readOnlyHint"]

    def state(index):
        result = results[index]["result"]
        assert not result["isError"]
        item = result["structuredContent"]
        assert item == json.loads(result["content"][0]["text"])
        return item["refresh"], item["scaling"]

    assert state(2) == ("automatic", "smooth")
    if writable:
        assert state(3) == state(5) == ("limit30", "pixel")
        assert results[4]["result"]["isError"] and results[7]["result"]["isError"]
        assert state(6) == state(8) == ("limit30", "smooth")
        assert state(9) == ("limit30", "antialias")
        assert state(10) == state(11) == ("limit60", "antialias")
        assert state(12) == ("limit60", "pixel")
    else:
        assert state(11) == state(2)
        assert all(results[i]["error"]["code"] == -32602 for i in (3, 4, 6, 7, 9, 10, 12))
        assert state(5) == state(8) == state(2)


run(False)
run(True)
print("顯示 MCP 工具清單、讀寫、保留未指定項目、錯誤隔離通過")
