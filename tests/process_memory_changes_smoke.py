"""Linux 實際配置與釋放記憶體，再以 CLI、MCP 和按需工具確認可讀回的排行。"""
import json
import mmap
import os
import subprocess
import sys
import time

agent = sys.argv[1]
monitor = sys.argv[2] if len(sys.argv) > 2 else "agenticos-monitor"
name = "top_memory_changes"


def run(*args, text="", reject=False):
    p = subprocess.run(args, input=text, capture_output=True, text=True, timeout=30)
    assert (p.returncode != 0) == reject, (args, p.stderr[:160])
    return p.stdout


def check(r):
    assert r["elapsed_ms"] >= 1000
    assert 0 < r["compared"] <= min(r["first_readable"], r["second_readable"])
    assert r["increased"] + r["decreased"] <= r["compared"]
    seen = set()
    for key, count, sign in [("largest_increases","increased",1), ("largest_decreases","decreased",-1)]:
        rows = r[key]
        assert len(rows) == min(10, r[count])
        assert rows == sorted(rows, key=lambda row: (-abs(row["delta_kib"]), row["pid"]))
        for row in rows:
            assert row["pid"] not in seen and row["start_ticks"] >= 0
            assert row["rss_kib"] - row["before_kib"] == row["delta_kib"]
            assert row["delta_kib"] * sign > 0
            seen.add(row["pid"])
    return r


# 兩次取樣間實際觸碰每一頁，避免只保留虛擬位址。僅要求觀測方向與大致量級。
size = 16 * 1024 * 1024
for key in ("largest_increases","largest_decreases"):
    p = subprocess.Popen([monitor,"processes","--memory-change","--json"], stdout=subprocess.PIPE, text=True)
    try:
        time.sleep(0.35)
        if key == "largest_increases":
            region = mmap.mmap(-1, size, flags=mmap.MAP_PRIVATE | mmap.MAP_ANONYMOUS)
            for i in range(0, size, mmap.PAGESIZE):
                region[i] = 1
        else:
            region.close()
        raw = p.communicate(timeout=20)[0]
        assert p.returncode == 0, p.returncode
    finally:
        if p.poll() is None:
            p.kill()
            p.wait()
    result = check(json.loads(raw))
    row = next((x for x in result[key] if x["pid"] == os.getpid()), None)
    assert row and abs(row["delta_kib"]) >= 8192, (key,result)
    print("實際記憶體增減",row["delta_kib"],"KiB")
for invalid in (["--cpu"], ["--memory-change"], ["--json","--json"], ["--virtual"]):
    run(monitor,"processes","--memory-change",*invalid,reject=True)
assert "DELTA_KiB" in run(monitor,"processes","--memory-change")
assert name in run(agent,"--find-tools","哪個程序記憶體增加最多","--json")
check(json.loads(json.loads(run(agent,"--local-tool",name,"{}"))["stdout"]))
run(agent,"--local-tool",name,'{"pid":"1"}',reject=True)


def call(flags, direct):
    target = {"name":name,"arguments":{}}
    params = target if direct else {"name":"agenticos.call","arguments":target}
    packets = [
        {"method":"initialize","id":1,"params":{"protocolVersion":"2025-11-25"}},
        {"method":"notifications/initialized"},
        {"method":"tools/call","id":2,"params":params},
    ]
    req = "".join(json.dumps(dict(packet,jsonrpc="2.0"))+"\n" for packet in packets)
    # 排除目標後仍保留一個可用的純計算工具，讓按需伺服器可啟動並實際拒絕這次調用。
    response = run(agent,"--mcp","--allow",name+",calculate",*flags,text=req)
    return next(r for r in map(json.loads,response.splitlines()) if r.get("id")==2)


for direct in (True,False):
    flags = [] if direct else ["--defer-tools","--parallel-queries"]
    reply = call(flags,direct)["result"]
    assert not reply["isError"], reply
    check(json.loads(reply["structuredContent"]["stdout"]))
    denied = call(flags+["--deny",name],direct)
    assert "error" in denied or denied["result"]["isError"]
    assert "largest_increases" not in str(denied)
print("記憶體增減純文字、JSON、工具搜尋、本機 CLI、標準與按需 MCP 及權限排除通過")
