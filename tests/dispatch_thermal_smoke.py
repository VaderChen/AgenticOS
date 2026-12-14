"""僅在 /sys/class/thermal 掛入測試熱區的 Linux 容器執行。"""
from pathlib import Path
import json
import select
import time
import subprocess
import sys

from dispatch_mcp_smoke import check as mcp

binary = sys.argv[1]
sensor = Path("/tmp/agenticos-test-temperature")
assert Path("/sys/class/thermal/thermal_zone7/temp").readlink() == sensor

def report(*cmd):
    return json.loads(subprocess.check_output(cmd, timeout=15))

for temp, state, kind in [(64000, "nominal", "passive"), (75000, "serious", "passive"),
                          (93000, "critical", "hot"), (62000, "nominal", "passive")]:
    sensor.write_text(str(temp))
    local = report(binary, "--local-tool", "system_pressure", "{}")
    monitor = report("agenticos-monitor", "pressure", "--json")
    for budget in [monitor["agent_dispatch"], local["agent_dispatch"], mcp(binary, False), mcp(binary, True)]:
        load = budget["load"]
        zone = load["linux_thermal_trip"]
        assert load["host_thermal_state"] == state, load
        assert (zone["zone"], zone["temperature_mc"], zone["kind"]) == (7, temp, kind)
        assert zone["active"] == (state != "nominal")
        if state != "nominal":
            assert budget["workers"] <= (1 if state == "critical" else (budget["capacity"]+1)//2)
            assert 1 <= budget["inference"]["threads"] <= max(1, budget["cores"]//(4 if state == "critical" else 2))
    assert f"host_thermal_state {state}" in local["stdout"].splitlines()
    print(temp, state, budget["workers"], budget["inference"]["threads"])
sensor.unlink()
load = report(binary, "--local-tool", "system_pressure", "{}")["agent_dispatch"]["load"]
assert load["host_thermal_state"] is None and "linux_thermal_trip" not in load

# 在同一個服務跨越取樣視窗，驗證進入和解除門檻不同。
with subprocess.Popen([binary, "--mcp", "--allow", "system_pressure"],
                      stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as service:
    def send(**msg):
        service.stdin.write(json.dumps(dict(jsonrpc="2.0", **msg))+"\n")
        service.stdin.flush()
        if "id" in msg:
            assert select.select([service.stdout], [], [], 10)[0], "MCP 回覆逾時"
            response = json.loads(service.stdout.readline())
            assert response["id"] == msg["id"], response
            return response["result"]

    try:
        send(id=1, method="initialize", params=dict(protocolVersion="2025-11-25"))
        send(method="notifications/initialized")
        for i, (temp, state) in enumerate([(76000, "serious"), (74000, "serious"), (71999, "nominal")], 2):
            sensor.write_text(str(temp))
            if i > 2:
                time.sleep(1.1)
            result = send(id=i, method="tools/call", params=dict(name="system_pressure", arguments={}))
            observed = result["structuredContent"]["agent_dispatch"]["load"]
            assert observed["host_thermal_state"] == state, observed
            assert observed["linux_thermal_trip"]["temperature_mc"] == temp
            print("常駐 MCP", temp, state)
    finally:
        service.stdin.close()
        try:
            service.wait(timeout=5)
        except subprocess.TimeoutExpired:
            service.kill()
