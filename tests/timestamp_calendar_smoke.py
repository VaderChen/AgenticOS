"""用 Python 日期函式交叉驗證 CLI 與 MCP，涵蓋完整的 400 年曆法週期。"""
from datetime import date, timedelta
import json
import subprocess
import sys


binary = sys.argv[1]
tool = "timestamp_convert"
requests = [
    dict(id=0, method="initialize", params={"protocolVersion": "2025-11-25"}),
    dict(method="notifications/initialized"),
]
expected = {}
for year in range(2000, 2400):
    for day in (date(year, 1, 1), date(year, 3, 1) - timedelta(days=1), date(year, 12, 31)):
        y, w, d = day.isocalendar()
        week = f"{y:04}-W{w:02}-{d}"
        ordinal = f"{year}-{day.timetuple().tm_yday:03}"
        seconds = (day - date(1970, 1, 1)).days * 86400
        result = dict(utc=f"{day}T00:00:00.000Z", seconds=seconds, milliseconds=seconds * 1000,
                      iso_week=week, ordinal=ordinal)
        for source in ("iso_week", "ordinal"):
            args = {"from": source, "text": result[source]}
            if year == 2000:
                assert json.loads(subprocess.check_output(
                    [binary, "--local-tool", tool, json.dumps(args)], timeout=15)) == result
            key = len(expected) + 1
            requests.append(dict(id=key, method="tools/call", params=dict(name=tool, arguments=args)))
            expected[key] = result

# 每批保留餘裕，避免超過 MCP 的 64 筆待處理上限。
for start in range(2, len(requests), 48):
    batch = requests[:2] + requests[start:start + 48]
    payload = "".join(json.dumps(dict(jsonrpc="2.0", **r)) + "\n" for r in batch)
    output = subprocess.check_output([binary, "--mcp", "--allow", tool], input=payload, text=True, timeout=120)
    for line in output.splitlines():
        reply = json.loads(line)
        if reply["id"] == 0:
            assert "serverInfo" in reply["result"]
            continue
        assert "result" in reply, reply
        assert reply["result"]["structuredContent"] == expected.pop(reply["id"]), reply
assert not expected, len(expected)
print("400 年曆法週期、6 筆 CLI 及 2400 筆 MCP 日期換算通過")
