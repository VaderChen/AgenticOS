"""在隔離容器中將 /sys/class/power_supply 指向 /tmp/mock-batteries，再執行本測試。"""
import json
from pathlib import Path
import select
import subprocess
import sys
import time

binary = sys.argv[1]
root = Path("/tmp/mock-batteries")
root.mkdir()
assert Path("/sys/class/power_supply").samefile(root)


def device(name, **fields):
    folder = root / name
    folder.mkdir(exist_ok=True)
    for key, value in fields.items():
        (folder / key).write_text(str(value) + "\n")


def check(budget, expected):
    assert budget["load"].get("discharging_pct") == expected, budget
    if expected is None or expected > 15:
        assert budget["reason"] != "battery", budget
    else:
        critical = expected <= 5
        assert budget["workers"] <= (1 if critical else (budget["capacity"]+1)//2), budget
        assert 1 <= budget["inference"]["threads"] <= max(1, budget["cores"]//(4 if critical else 2))
    return budget["reason"]


def cli(expected):
    raw = subprocess.check_output(["agenticos-monitor", "pressure", "--json"], timeout=10)
    budget = json.loads(raw)["agent_dispatch"]
    local = json.loads(subprocess.check_output([binary,"--local-tool","system_pressure","{}"], timeout=10))
    check(local["agent_dispatch"], expected)
    lines = [s for s in local["stdout"].splitlines() if s.startswith("discharging_pct ")]
    assert lines == ([] if expected is None else [f"discharging_pct {expected}"])
    if expected is not None:
        launcher = subprocess.check_output([binary, "--local-ai-budget", "--launcher"],text=True,timeout=10)
        if expected <= 15:
            assert 1 <= int(launcher.split()[1]) <= max(1,budget["cores"]//(4 if expected<=5 else 2))
    print("電量",expected,"調度",check(budget,expected),"工作數",budget["workers"])


device("mouse",scope="Device",type="Battery",status="Discharging",capacity=1)
device("BAT9",type="Battery",present=0)
device("AC",type="Mains",online=0)
cli(None)
device("BAT0",type="Battery",status="Discharging",capacity=16)
cli(16)
for pct in (15,6,5,0):
    device("BAT0",capacity=pct)
    cli(pct)
device("BAT0",capacity=101)
cli(None)
device("BAT0",energy_now=3,energy_full=100)
cli(3)
device("BAT1",type="Battery",status="Not charging",capacity=20)
cli(None)
device("BAT1",energy_now=60,energy_full=300)
cli(15)
device("BAT0",status="Charging")
cli(None)
device("BAT0",status="Discharging")
device("BAT1",present=0)

with subprocess.Popen([binary, "--mcp", "--allow", "system_pressure","--defer-tools"],
                      stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as service:
    def send(**msg):
        service.stdin.write(json.dumps(dict(jsonrpc="2.0",**msg))+"\n")
        service.stdin.flush()
        if "id" in msg:
            assert select.select([service.stdout],[],[],10)[0], "MCP 逾時"
            reply=json.loads(service.stdout.readline())
            assert reply["id"]==msg["id"],reply
            return reply["result"]

    try:
        send(id=1,method="initialize",params=dict(protocolVersion="2025-11-25"))
        send(method="notifications/initialized")
        for n, expected in enumerate([3,None,3],2):
            device("AC",online=int(expected is None))
            if n>2:
                time.sleep(2.1)
            result=send(id=n,method="tools/call",params=dict(name="agenticos.call",
                arguments=dict(name="system_pressure",arguments={})))
            assert not result["isError"],result
            print("同一連線調度",check(result["structuredContent"]["agent_dispatch"],expected))
    finally:
        service.stdin.close()
        service.wait(timeout=5)
