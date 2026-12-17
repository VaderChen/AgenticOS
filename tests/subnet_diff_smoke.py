"""以標準函式庫核對網段差集及各工具入口。"""
import ipaddress
import json
import random
import subprocess
import sys


def run(*args, data=""):
    return subprocess.check_output([sys.argv[1], *args], input=data, text=True, timeout=15)


rng = random.Random(71)
for family, bits in [(ipaddress.IPv4Network, 32), (ipaddress.IPv6Network, 128)]:
    for p, q in [(0, bits), (bits, 0), (bits, bits), (0, 0)] + [
        (rng.randrange(bits + 1), rng.randrange(bits + 1)) for _ in range(32)
    ]:
        value = rng.getrandbits(bits)
        a = family((value, p), strict=False)
        b = family((value if p <= q else rng.getrandbits(bits), q), strict=False)
        expected = sorted(a.address_exclude(b)) if b.subnet_of(a) else ([] if a.overlaps(b) else [a])
        result = json.loads(run("--subnet", str(a), str(b)))
        assert result["comparison"]["remaining"] == list(map(str, expected)), (a, b)

name = "subnet_calc"
args = dict(query="10.1.2.3/24 10.1.2.88/26")
expected = json.loads(run("--local-tool", name, json.dumps(args)))
assert expected["comparison"]["remaining"] == ["10.1.2.0/26", "10.1.2.128/25"]
assert name in run("--find-tools", "排除網段", "--limit", "1")
call = dict(name=name, arguments=args)
for deferred in (False, True):
    msgs = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized"),
            dict(id=2, method="tools/call", params=dict(name="agenticos.call", arguments=call) if deferred else call)]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg))+"\n" for msg in msgs)
    result = run("--mcp", "--allow", name, *(["--defer-tools"] if deferred else []), data=wire)
    assert json.loads(result.splitlines()[-1])["result"]["structuredContent"] == expected
print("72 組網段差集、工具搜尋、直接與延遲 MCP 通過")
