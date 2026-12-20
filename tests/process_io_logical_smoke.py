"""在隔離的 Linux 測試環境核對邏輯讀寫量及同一時間的儲存層讀寫量。"""
import json
import subprocess
import sys

agent, monitor = sys.argv[1:]
tool = "rank_io_processes"
worker = """
import os, time
source = os.open('/dev/zero', os.O_RDONLY)
sink = os.open('/dev/null', os.O_WRONLY)
print('ready', flush=True)
while True:
    os.write(sink, os.read(source, 4096))
    time.sleep(.002)
"""


def invoke(*args, data=None):
    return subprocess.check_output(args, input=data, text=True, timeout=12)


def check(report, metric):
    if "stdout" in report:
        report = json.loads(report["stdout"])
    assert report["sort_by"] == metric
    row = next(r for r in report["processes"] if r["pid"] == child.pid)
    assert row["logical_read_bytes"] > 0 and row["logical_write_bytes"] > 0, row
    assert row["total_bytes_per_sec"] == 0 and "total_calls_per_sec" not in row, row
    for direction in ("read", "write"):
        size = row[f"logical_{direction}_bytes"]
        rate = row[f"logical_{direction}_bytes_per_sec"]
        assert round(rate * row["elapsed_seconds"]) == size
    total = row["logical_read_bytes_per_sec"] + row["logical_write_bytes_per_sec"]
    assert row["logical_total_bytes_per_sec"] == total
    field = metric + "_bytes_per_sec"
    rates = [r[field] for r in report["processes"]]
    assert rates == sorted(rates, reverse=True)
    print(metric, round(row[field]), "B/s，儲存層 0 B/s")


child = subprocess.Popen([sys.executable, "-c", worker], stdout=subprocess.PIPE, text=True)
try:
    assert child.stdout.readline().strip() == "ready"
    check(json.loads(invoke(monitor, "top-io", "--sort", "logical_read", "--json")), "logical_read")
    check(json.loads(invoke(agent, "--local-tool", tool, '{"metric":"logical_write"}')), "logical_write")
    messages = [
        dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params=dict(name=tool, arguments=dict(metric="logical_total"))),
    ]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg)) + "\n" for msg in messages)
    reply = json.loads(invoke(agent, "--mcp", "--allow", tool, data=wire).splitlines()[-1])["result"]
    assert not reply["isError"], reply
    check(reply["structuredContent"], "logical_total")
finally:
    child.terminate()
    child.wait(timeout=5)

# 讓可比對的活躍程序數超出前十名。系統呼叫合計必須包含榜外程序。
children = []
try:
    for _ in range(13):
        child = subprocess.Popen([sys.executable, "-c", worker],stdout=subprocess.PIPE,text=True)
        children.append(child)
        assert child.stdout.readline().strip() == "ready"
    for key, unit, suffix in [("calls","calls/s","calls_per_sec"), ("logical_read","B/s","bytes_per_sec")]:
        params = dict(name="process-io",arguments=dict(metric=key))
        messages = [dict(id=1,method="initialize",params=dict(protocolVersion="2025-11-25")),
                    dict(method="notifications/initialized"),
                    dict(id=2,method="agenticos/runPrompt",params=params)]
        wire = "".join(json.dumps(dict(jsonrpc="2.0",**msg))+"\n" for msg in messages)
        result = json.loads(invoke(agent,"--mcp","--allow",tool,data=wire).splitlines()[-1])["result"]
        assert result["results"][0]["name"] == tool
        data = json.loads(result["results"][0]["result"]["stdout"])
        rates = data["compared_rates"]
        assert rates["unit"] == unit
        assert data["active_processes"] >= 13 and len(data["processes"]) == 10
        for direction in ("read","write"):
            field = ("logical_" if key.startswith("logical") else "")+direction+"_"+suffix
            assert rates[direction] > sum(r[field] for r in data["processes"])
        print(key,"已核對榜外程序讀寫合計",data["active_processes"])
finally:
    for child in children:
        child.terminate()
        child.wait(timeout=5)

assert "可比對程序速率合計" in invoke(monitor,"top-io","--sort","write")
query = dict(ref={"type":"ref/prompt","name":"process-io"},argument={"name":"metric","value":"logical_"})
messages = [dict(id=1,method="initialize",params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized"),
            dict(id=2,method="completion/complete",params=query)]
wire = "".join(json.dumps(dict(jsonrpc="2.0",**msg))+"\n" for msg in messages)
for flags in ([],["--defer-tools"]):
    answer = json.loads(invoke(agent,"--mcp","--allow",tool,*flags,data=wire).splitlines()[-1])
    assert set(answer["result"]["completion"]["values"]) == {"logical_read","logical_write","logical_total"}, answer
print("讀寫純文字、一般與按需 MCP 指標補全通過")
