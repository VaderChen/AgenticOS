"""限測試容器，以自身程序模擬推論服務，核對啟動參數與 PID 重用。"""
import json
import os
from pathlib import Path
import subprocess
import sys

binary = "/opt/agenticos/agenticos"
runtime = Path("/run/agenticos-local-ai/runtime")


def call(*args, data=""):
    return subprocess.check_output([binary, *args], text=True, input=data, timeout=15)


def pressure(defer):
    params = dict(name="system_pressure", arguments={})
    args = ["--mcp", "--allow", "system_pressure"]
    if defer:
        args.append("--defer-tools")
        params = dict(name="agenticos.call", arguments=params)
    requests = [
        dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params=params),
    ]
    raw = "".join(json.dumps(dict(jsonrpc="2.0", **msg)) + "\n" for msg in requests)
    reply = json.loads(call(*args, data=raw).splitlines()[-1])
    data = reply["result"]["structuredContent"]
    check_image(data["agent_dispatch"]["inference"])
    return data["inference_launch"]


def check_image(budget):
    assert budget["image_offload_limit_mib"] == 0, budget
    assert budget["image_offload_state"] == ("pressure" if budget["host_offload_blocked"] else "reserve"), budget


if __name__ == "__main__":
    assert os.environ.get("ISOLATED_LAUNCH_TEST") == "1"
    assert sys.argv[1:] == ["--threads","3","--threads-batch","2","--cache-ram","0","--model","private-model"]
    ticks = int(Path("/proc/self/stat").read_text().rsplit(") ", 1)[1].split()[19])
    wanted = dict(threads=3, threads_batch=2, cache_ram_mib=0)
    with runtime.open("x") as stream:
        stream.write(f"v1\t{os.getpid()}\t{ticks}\tcpu\tnone\tqwen4-35b-a3b\n")
    try:
        result = call("--local-ai-status","--json")
        check_image(json.loads(result)["inference"])
        assert "主記憶體可承接的圖片權重上限" in call("--local-ai-status")
        assert call("--local-ai-status","--budget-ui","--image").splitlines()[1] in ("I pressure 0", "I reserve 0")
        assert "private-model" not in result and json.loads(result)["launch"] == wanted, result
        assert call("--local-ai-status","--budget-ui").split()[2:] == ["0","3","2"]
        for mode in (False,True):
            assert pressure(mode) == wanted
        subprocess.run(["/host"],check=True,timeout=50)
        runtime.write_text(f"v1\t{os.getpid()}\t{ticks+1}\tcpu\tnone\tqwen4-35b-a3b\n")
        assert "launch" not in json.loads(call("--local-ai-status","--json"))
        assert call("--local-ai-status","--budget-ui").split()[2:] == ["-"]*3
        assert pressure(False) is None
        print("CLI、桌面、直接與按需 MCP、過期程序資料驗證通過")
    finally:
        runtime.unlink()
