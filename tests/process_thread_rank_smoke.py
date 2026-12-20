"""在隔離的 Linux PID 空間比對實際執行緒數、CLI 與兩種 MCP 路徑。"""
import json
import os
from pathlib import Path
import subprocess
import sys
import threading
import time

tool = "top_thread_processes"


def mcp(binary, deferred, tool=tool):
    args = [binary, "--mcp", "--allow", tool]
    call = dict(name=tool, arguments={})
    if deferred:
        args.append("--defer-tools")
        call = dict(name="agenticos.call", arguments=call)
    calls = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
             dict(method="notifications/initialized"),
             dict(id=2, method="tools/call", params=call)]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg)) + "\n" for msg in calls)
    output = subprocess.check_output(args, input=wire, text=True, timeout=15)
    reply = next(r for r in map(json.loads, output.splitlines()) if r.get("id") == 2)
    assert not reply["result"]["isError"], reply
    return json.loads(reply["result"]["structuredContent"]["stdout"])


def discovery(binary):
    for query in ["哪個程序的執行緒最多", "top processes by thread count", "スレッド数ランキング", "스레드 수 순위"]:
        cmd = [binary, "--find-tools", query, "--json", "--limit", "1"]
        result = json.loads(subprocess.check_output(cmd, timeout=10))
        assert result["matches"][0]["tool"]["name"] == tool, (query, result)
    print("四語執行緒排行探索通過")


def check_times(binary):
    hz = os.sysconf("SC_CLK_TCK")
    cases = [
        ("--oldest", "oldest_processes", ["最早啟動的程序", "longest running processes", "起動が最も古いプロセス", "가장 오래된 프로세스"]),
        ("--newest", "newest_processes", ["最近啟動的程序", "recently started processes", "最近起動したプロセス", "최근 시작한 프로세스"]),
        ("--cpu-time", "top_cpu_time_processes", ["累計 CPU 時間排行", "top processes by CPU time", "累積 CPU 時間ランキング", "누적 CPU 시간 순위"]),
    ]
    names = [name for _, name, _ in cases] + [
        "top_memory_processes", "top_cpu_processes", "top_memory_changes", "top_thread_processes",
        "top_virtual_processes", "top_major_fault_processes", "top_minor_fault_processes",
    ]
    calls = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
             dict(method="notifications/initialized"), dict(id=2, method="tools/list", params={})]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg)) + "\n" for msg in calls)
    answer = subprocess.check_output([binary, "--mcp", "--allow", ",".join(names), "--page-size", "32"],
                                     input=wire, text=True, timeout=12)
    published = {t["name"]: t for t in json.loads(answer.splitlines()[-1])["result"]["tools"]}
    assert set(published) == set(names)
    flags = dict(readOnlyHint=True, destructiveHint=False, openWorldHint=False)
    for name in names:
        spec = json.loads(subprocess.check_output([binary, "--local-tool", "--describe", name]))
        assert published[name]["annotations"] == spec["annotations"] == flags
    # 等程序空轉滿一秒後停下，核對整秒讀值與原始刻度。
    script = "import time\nwhile time.process_time() < 1.05: pass\nprint('ready', flush=True)\ntime.sleep(90)"
    with subprocess.Popen([sys.executable, "-c", script], stdout=subprocess.PIPE, text=True) as child:
        try:
            assert child.stdout.readline().strip() == "ready"
            time.sleep(.08)
            stat = Path(f"/proc/{child.pid}/stat").read_text().rsplit(")", 1)[1].split()
            cpu, start = int(stat[11]) + int(stat[12]), int(stat[19])
            assert cpu >= hz
            for flag, name, queries in cases:
                for query in queries:
                    result = json.loads(subprocess.check_output([binary, "--find-tools", query, "--json", "--limit", "1"], timeout=10))
                    assert result["matches"][0]["tool"]["name"] == name, (query, result)
                cmd = ["agenticos-monitor", "processes", flag]
                text = subprocess.check_output(cmd, text=True, timeout=10)
                assert text.startswith("PID\tAGE_S\tCPU_S\tSTART_TICKS\tCPU_TICKS\tHZ\tCOMMAND\n")
                assert any(line.startswith(f"{child.pid}\t") for line in text.splitlines()), text
                before = int(time.clock_gettime(time.CLOCK_BOOTTIME) * hz)
                raw = json.loads(subprocess.check_output([binary, "--local-tool", name, "{}"], timeout=12))
                for rows in [json.loads(subprocess.check_output(cmd + ["--json"], timeout=10)),
                             json.loads(raw["stdout"]), mcp(binary, False, name), mcp(binary, True, name)]:
                    assert 1 <= len(rows) <= 10 and all(r["name"] != "agenticos-monit" for r in rows), rows
                    field = "cpu_ticks" if flag == "--cpu-time" else "start_ticks"
                    sign = 1 if flag == "--oldest" else -1
                    assert rows == sorted(rows, key=lambda r: (sign*r[field], r["pid"])), rows
                    own = next(r for r in rows if r["pid"] == child.pid)
                    assert (own["start_ticks"], own["cpu_ticks"], own["cpu_seconds"], own["ticks_per_second"]) == (start, cpu, cpu // hz, hz), own
                    after = int(time.clock_gettime(time.CLOCK_BOOTTIME) * hz)
                    assert (before-start)//hz <= own["age_seconds"] <= (after-start)//hz, own
                for bad in ["--cpu", "--threads", "--oldest", "--newest", "--cpu-time", "--unknown"]:
                    assert subprocess.run(cmd + [bad], capture_output=True, timeout=10).returncode
        finally:
            child.terminate()
    print("累計 CPU 時間與啟動先後排行、四語探索、唯讀標示、CLI、本機工具、直接與按需 MCP 通過")


def check(binary):
    command = ["agenticos-monitor", "processes", "--threads"]
    expected = len(list(Path("/proc/self/task").iterdir()))
    start = int(Path("/proc/self/stat").read_text().rsplit(")", 1)[1].split()[19])
    assert expected >= 13
    text = subprocess.check_output(command, text=True, timeout=10)
    assert f"\n{os.getpid()}\t{expected}\t" in text, text
    for rows in [json.loads(subprocess.check_output(command + ["--json"], timeout=10)),
                 mcp(binary, False), mcp(binary, True)]:
        assert 1 <= len(rows) <= 10
        assert rows == sorted(rows, key=lambda r: (-r["threads"], r["pid"]))
        own = next(r for r in rows if r["pid"] == os.getpid())
        assert own["threads"] == expected and own["start_ticks"] == start, own
    for bad in [["--cpu"], ["--threads"], ["--json", "--json"]]:
        assert subprocess.run(command + bad, capture_output=True, timeout=10).returncode
    print("執行緒排行與核心、CLI、直接 MCP、按需 MCP 核對通過")


def check_virtual(binary):
    name = "top_virtual_processes"
    command = ["agenticos-monitor", "processes", "--virtual"]
    for query in ["虛擬記憶體排行", "top processes by virtual memory", "仮想メモリランキング", "가상 메모리 순위"]:
        found = subprocess.check_output([binary, "--find-tools", query, "--json", "--limit", "1"])
        assert json.loads(found)["matches"][0]["tool"]["name"] == name, query
    # 另外保留一塊位址空間，不觸碰頁面。待測程序在讀取期間保持靜止。
    program = "import mmap,signal; region=mmap.mmap(-1, 128<<20); print('ready',flush=True); signal.pause()"
    with subprocess.Popen([sys.executable, "-c", program], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, text=True) as child:
        try:
            assert child.stdout.readline().strip() == "ready"
            fields = Path(f"/proc/{child.pid}/stat").read_text().rsplit(")", 1)[1].split()
            start, size = int(fields[19]), int(fields[20]) // 1024
            assert size >= 128 * 1024
            text = subprocess.check_output(command, text=True, timeout=10)
            assert f"\n{child.pid}\t{size}\t" in text, (size,text)
            for rows in [json.loads(subprocess.check_output(command + ["--json"], timeout=10)),
                         mcp(binary, False, name), mcp(binary, True, name)]:
                assert 1 <= len(rows) <= 10
                assert rows == sorted(rows, key=lambda r: (-r["virtual_kib"], r["pid"]))
                own = next(r for r in rows if r["pid"] == child.pid)
                assert own["virtual_kib"] == size and own["start_ticks"] == start, own
        finally:
            child.terminate()
    for option in ["--threads", "--cpu", "--virtual"]:
        assert subprocess.run(command + [option], capture_output=True, timeout=10).returncode
    print("虛擬記憶體四語探索、核心快照、CLI、直接與按需 MCP 通過")


def check_faults(binary):
    cases = [
        ("major", "majflt", 9, ["主要缺頁排行", "top processes by major page faults",
                               "メジャーページフォルトランキング", "주요 페이지 폴트 순위"]),
        ("minor", "minflt", 7, ["次要缺頁排行", "top processes by minor page faults",
                               "マイナーページフォルトランキング", "경미한 페이지 폴트 순위"]),
    ]
    program = "import signal; data=bytearray(8<<20); print('ready',flush=True); signal.pause()"
    with subprocess.Popen([sys.executable, "-c", program], stdout=subprocess.PIPE, text=True) as child:
        try:
            assert child.stdout.readline().strip() == "ready"
            stat = Path(f"/proc/{child.pid}/stat").read_text().rsplit(")", 1)[1].split()
            for kind, field, index, queries in cases:
                name = f"top_{kind}_fault_processes"
                for query in queries:
                    found = subprocess.check_output([binary, "--find-tools", query, "--json", "--limit", "1"])
                    assert json.loads(found)["matches"][0]["tool"]["name"] == name, (query, found)
                command = ["agenticos-monitor", "processes", f"--{kind}-faults"]
                count = int(stat[index])
                assert f"\n{child.pid}\t{count}\t" in subprocess.check_output(command, text=True)
                for rows in [json.loads(subprocess.check_output(command + ["--json"])),
                             mcp(binary, False, name), mcp(binary, True, name)]:
                    assert 1 <= len(rows) <= 10
                    assert rows == sorted(rows, key=lambda r: (-r[field], r["pid"]))
                    own = next(r for r in rows if r["pid"] == child.pid)
                    assert (own[field], own["start_ticks"]) == (count, int(stat[19])), own
                for extra in ["--virtual", "--major-faults", "--minor-faults", "--threads"]:
                    assert subprocess.run(command + [extra], capture_output=True).returncode
        finally:
            child.terminate()
    print("兩種缺頁排行、四語探索、CLI、直接與按需 MCP 核對通過")


if __name__ == "__main__":
    check_times(sys.argv[1])
    check_faults(sys.argv[1])
    check_virtual(sys.argv[1])
    discovery(sys.argv[1])
    stop = threading.Event()
    workers = [threading.Thread(target=stop.wait) for _ in range(12)]
    try:
        for thread in workers:
            thread.start()
        check(sys.argv[1])
    finally:
        stop.set()
        for thread in workers:
            if thread.ident is not None:
                thread.join()
