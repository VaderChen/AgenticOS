"""在同一個 Linux MCP 工作階段檢查實際換頁率與文字輸出。"""
import json
import subprocess
import sys
import time

with subprocess.Popen([sys.argv[1], "--mcp", "--allow", "system_pressure"],
                      stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as proc:
    def send(method, params, key=None):
        message = dict(jsonrpc="2.0", method=method, params=params)
        if key is not None:
            message["id"] = key
        print(json.dumps(message), file=proc.stdin, flush=True)
        if key is not None:
            response = json.loads(proc.stdout.readline())
            assert response["id"] == key and "result" in response, response
            return response["result"]

    send("initialize", dict(protocolVersion="2025-11-25"), 1)
    send("notifications/initialized", {})
    params = dict(name="system_pressure", arguments={})
    first = send("tools/call", params, 2)["structuredContent"]
    assert first["agent_dispatch"]["load"]["paging"] is None
    time.sleep(0.65)
    second = send("tools/call", params, 3)["structuredContent"]
    dispatch = second["agent_dispatch"]
    rate = dispatch["load"]["paging"]
    assert rate and rate["level"] in {"normal", "busy", "heavy"}, dispatch
    for key in ("in_kib_s", "out_kib_s"):
        assert rate[key] >= 0
        assert f"swap_{key} {rate[key]}" in second["stdout"].splitlines()
    if rate["level"] == "heavy":
        assert dispatch["workers"] == 1 and dispatch["inference"]["host_offload_blocked"]
    print("同一 MCP 工作階段的換頁統計通過", rate)
