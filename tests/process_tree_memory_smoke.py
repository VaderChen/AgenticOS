"""Linux 客體。用有共用頁和私有頁的三代程序比對核心、CLI、範本與 MCP。"""
import json
import os
from pathlib import Path
import subprocess
import sys

binary = sys.argv[1]
tool = "process_tree_memory"
prompt = "process-tree-memory"
fixture = r"""
import ctypes, os, signal, sys
api=ctypes.CDLL(None)
def name(title):
    assert api.prctl(15, title, 0, 0, 0)==0

# 四個程序共用一條管線，每次將識別碼連同換行一起寫入。
def ready():
    os.write(1, f"{os.getpid()}\n".encode())

def worker(title,mb,child=False):
    name(title)
    if child:
        pid=os.fork()
        if not pid:
            worker(b"Painter",5)
    local=bytearray(mb*1024*1024)
    ready()
    signal.pause()
    os._exit(0)

name(b"Workspace")
shared=bytearray(12*1024*1024)
if not os.fork():
    worker(b"Renderer",8,True)
if not os.fork():
    worker(b"Worker",2)
ready()
sys.stdin.readline()
if not os.fork():
    name(b"Hidden")
    assert api.prctl(4,0,0,0,0)==0
    ready()
    signal.pause()
signal.pause()
"""


def run(*args, data="", fail=False):
    p = subprocess.run(args, input=data, text=True, capture_output=True, timeout=20)
    assert (p.returncode != 0) == fail, (args, p.returncode, p.stderr[:400], p.stdout[:200])
    return p.stdout


def mcp(args, deferred):
    cmd = [binary, "--mcp", "--allow", tool]
    call = dict(name=tool, arguments=args)
    if deferred:
        cmd += ["--defer-tools"]
        call = dict(name="agenticos.call", arguments=call)
    wire = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized"), dict(id=2, method="tools/call", params=call)]
    data = "".join(json.dumps(dict(jsonrpc="2.0", **msg))+"\n" for msg in wire)
    reply = next(r for r in map(json.loads, run(*cmd, data=data).splitlines()) if r.get("id") == 2)
    assert not reply["result"]["isError"], reply
    return reply["result"]["structuredContent"]


def rpc(method, params):
    request = dict(id=3, jsonrpc="2.0", method=method, params=params)
    reply = json.loads(run(binary, "--local-tool", "--prompt-request", "--allow", tool, data=json.dumps(request)))
    return reply["result"]


def kernel(pid):
    proc = Path("/proc") / str(pid)
    fields = {}
    for line in (proc / "smaps_rollup").read_text().splitlines():
        k, _, v = line.partition(":")
        if v.strip().endswith(" kB"):
            fields[k] = int(v.split()[0])
    return fields


def check(child):
    pids = {int(child.stdout.readline()) for _ in range(4)}
    assert len(pids) == 4 and child.pid in pids
    pid = str(child.pid)
    cli = ["agenticos-monitor", "process-tree-memory", pid]
    args = {"pid": pid}
    params = {"name": prompt, "arguments": args}
    index = json.loads(run("agenticos-monitor", "process-tree", pid, "descendants", "--json"))
    assert set(item["pid"] for item in index["entries"]) == pids
    kernel_values = {i: kernel(i) for i in pids}
    report = json.loads(run(*cli, "--json"))
    ticks = str(report["start_ticks"])
    assert json.loads(run(*cli, ticks, "--json"))["start_ticks"] == int(ticks)
    wrong = str(int(ticks) + 1)
    assert not run(*cli, wrong, "--json", fail=True)
    assert not run(*cli, "invalid", fail=True)
    def ui(target, stamp):
        return run("agenticos-monitor", "process-resources", str(target), stamp, "tree-memory", "--ui")
    assert ui(pid, wrong) == "E\tchanged\n"
    panel = ui(pid, ticks).splitlines()
    assert panel[0].startswith("B\t4\t4\t0\t0\t") and panel[-1] == "END\tok"
    assert {int(line.split("\t")[1]) for line in panel[1:-1]} == pids
    text = run(*cli)
    assert "PSS" in text and "4/4" in text and "Renderer" in text
    items = rpc("prompts/list", {})["prompts"]
    entry = next(w for w in items if w["name"] == prompt)
    assert rpc("agenticos/checkPrompt", params)["dispatched"] is False
    assert rpc("agenticos/findPrompts", {"query":"app:Agent 工作範本"})["prompts"][0]["name"] == prompt
    assert rpc("agenticos/findPrompts", {"query":tool})["prompts"][0]["name"] == prompt
    workflow = rpc("agenticos/runPrompt", params)
    assert workflow["results"][0]["name"] == tool
    local = json.loads(run(binary, "--local-tool", tool, json.dumps(args)))
    for r in [report, local, mcp(args, False), mcp(args, True), workflow["results"][0]["result"]]:
        assert r["pid"] == child.pid and r["start_ticks"] == report["start_ticks"]
        assert r["complete"] and r["sampled"] == r["visible"] == 4, r
        assert r["limited"] == 0 and r["other_count"] == 0 and r["other_pss_kib"] == 0
        assert {m["pid"] for m in r["top"]} == pids
        assert sorted(m["depth"] for m in r["top"]) == [0, 1, 1, 2]
        assert [m["pss_kib"] for m in r["top"]] == sorted((m["pss_kib"] for m in r["top"]), reverse=True)
        assert r["rss_kib"] - r["pss_kib"] >= 30*1024
        for key in ["pss_kib", "rss_kib", "private_kib", "swap_pss_kib"]:
            if r[key] is not None:
                assert r[key] == sum(m[key] for m in r["top"])
        for m in r["top"]:
            ref = kernel_values[m["pid"]]
            for key, field in [("rss_kib", "Rss"), ("pss_kib", "Pss")]:
                assert abs(m[key]-ref[field]) < 128, (key, m, ref)
    for bad in ["0", "1;id", "-2", "999999999999", ""]:
        run(binary, "--local-tool", "--check-prompt", prompt, json.dumps({"pid": bad}), fail=True)
        run(binary, "--local-tool", tool, json.dumps({"pid": bad}), fail=True)
    run(binary, "--local-tool", "--run-prompt", prompt, json.dumps(args), "--deny", tool, fail=True)
    run(binary, "--local-tool", tool, json.dumps(args), "--deny", tool, fail=True)
    run(binary, "--local-tool", "--analysis-request", data=json.dumps(dict(jsonrpc="2.0",id=1,
        method="tools/call",params={"name":tool,"arguments":args})),fail=True)
    child.stdin.write("\n")
    child.stdin.flush()
    hidden = int(child.stdout.readline())
    partial = rpc("agenticos/runPrompt", params)
    incomplete = partial["results"][0]["result"]
    assert not incomplete["complete"] and incomplete["sampled"] == 4 and incomplete["visible"] == 5, incomplete
    assert incomplete["skipped"]["unreadable"] == 1
    empty = json.loads(run("agenticos-monitor", "process-tree-memory", str(hidden), "--json"))
    assert empty["pss_kib"] is None and empty["top"] == [] and not empty["complete"]
    assert empty["other_pss_kib"] is None and empty["other_count"] == 0
    assert ui(hidden, str(empty["start_ticks"])) == "B\t0\t1\t0\t0\t-\t-\t-\t-\t-\nEND\tok\n"
    assert ui(pid, ticks).startswith("B\t4\t5\t0\t0\t")
    if os.getenv("AOS_TEST_TREE_EXPORT") == "1":
        print("TREE_FIXTURE", json.dumps(dict(entry=entry, workflow=workflow, partial=partial, empty=empty),
                                         ensure_ascii=False, separators=(",", ":")))
    print("三代程序、分攤與私有常駐量、索引、權限、部分取樣、CLI、工作範本與一般及按需 MCP 均通過")


with subprocess.Popen([sys.executable, "-u", "-c", fixture], stdin=subprocess.PIPE,
                      stdout=subprocess.PIPE, text=True, start_new_session=True) as child:
    try:
        check(child)
    finally:
        os.killpg(child.pid, 9)
run("agenticos-monitor", "process-tree-memory", str(child.pid), "--json", fail=True)
