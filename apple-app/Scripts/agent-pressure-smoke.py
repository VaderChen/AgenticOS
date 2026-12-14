"""用 ARM64 監視器核對 Apple 主機讀值、壓力分級和桌面資料列。"""
import json
import os
from pathlib import Path
import sys
import subprocess
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
import host_metrics
from linuxarm64 import LinuxProcess


def execute(binary, *args, stdin=None):
    with tempfile.TemporaryDirectory() as folder, tempfile.TemporaryFile() as wire:
        profile = Path(folder)
        root = profile / "root"
        (root / "tmp").mkdir(parents=True)
        (root / "proc").mkdir()
        reader, writer = os.pipe()
        try:
            guest = LinuxProcess(root, profile, width=64, height=64, control=reader, wire=wire.fileno())
            try:
                if stdin is not None:
                    payload = root / "query"
                    payload.write_text(stdin)
                    guest.descriptors[0].host = os.open(payload, os.O_RDONLY)
                guest.load(binary, ["/monitor", *args], ["LANG=C", "HOME=/tmp"], "/monitor")
                status = guest.run()
                wire.seek(0)
                output = wire.read().decode()
                assert status == 0, (status, output)
                return output
            finally:
                guest.shutdown()
        finally:
            os.close(reader)
            os.close(writer)


def main(binary):
    def read():
        return json.loads(execute(binary, "pressure", "--json"))["agent_dispatch"]

    with tempfile.TemporaryDirectory() as folder:
        probe = Path(folder) / "concurrent"
        subprocess.run(["zig", "cc", "-target", "aarch64-linux-musl", "-static", "-pthread",
                        "-O2", "-UNDEBUG", "-Wall", "-Wextra", "-Werror", Path(__file__).with_suffix(".c"),
                        "-o", probe], check=True)
        assert "AOS_GUEST_IO_PASS" in execute(probe)
        print("四筆獨立請求同時等待，反向回覆通過", flush=True)
    live = read()
    print("主機快照", live, flush=True)
    assert live["load"]["available_pct"] is not None
    thermal, saving = host_metrics.energy_state()
    assert thermal in ("nominal", "fair", "serious", "critical", None)
    assert saving in (True, False, None)
    original = host_metrics.sysctl
    messages = [
        dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params=dict(name="system_pressure", arguments={})),
    ]
    query = "".join(json.dumps(dict(jsonrpc="2.0", **m)) + "\n" for m in messages)
    for code, name in [(2, "warning"), (4, "critical"), (1, "normal"), (0, None)]:
        def sysctl(key, result):
            if key == b"hw.activecpu":
                result.value = 8
                return True
            if key != b"kern.memorystatus_vm_pressure_level":
                return original(key, result)
            result.value = code
            return bool(code)

        with patch.object(host_metrics, "sysctl", sysctl), patch.object(
                host_metrics, "energy_state", return_value=(None, None)):
            budget = read()
            assert budget["load"]["host_memory_pressure"] == name, budget
            assert budget["capacity"] == 4
            if budget["load"]["available_pct"] > 12:
                assert budget["workers"] == {1: 4, 2: 2, 4: 1, 0: 4}[code]
            if code == 4:
                assert budget["workers"] == 1 and budget["reason"] == "memory"
                output = execute(binary.with_name("agenticos"), "--mcp", "--allow",
                                 "system_pressure", stdin=query)
                report = json.loads(output.splitlines()[-1])["result"]["structuredContent"]
                assert report["agent_dispatch"]["workers"] == 1
                assert report["agent_dispatch"]["load"]["host_memory_pressure"] == "critical"
                rows = execute(binary, "read", "local", "--memory", "--ui-events")
                assert "agent_dispatch" in rows and "1 / " in rows, rows
            if code == 2:
                assert budget["workers"] <= (budget["capacity"] + 1) // 2
            print(name, budget["workers"], budget["reason"], flush=True)

    # 固定記憶體與核心數，讓測試結果不受同一台 Mac 的其他任務影響。
    def fixture(key, result):
        if key == b"hw.activecpu":
            result.value = 8
            return True
        if key == b"hw.memsize":
            result.value = 1024 * 1024
            return True
        if key == b"kern.memorystatus_vm_pressure_level":
            result.value = 1
            return True
        return original(key, result)

    for state, low, workers, reason in [
        ("nominal", False, 4, "capacity"),
        ("fair", True, 2, "low_power"),
        ("serious", False, 2, "thermal"),
        ("critical", True, 1, "thermal"),
        ("nominal", False, 4, "capacity"),
        (None, None, 4, "capacity"),
    ]:
        with patch.object(host_metrics, "sysctl", fixture), patch.object(
                host_metrics, "energy_state", return_value=(state, low)):
            budget = read()
            assert budget["load"]["host_thermal_state"] == state, budget
            assert budget["load"]["host_low_power"] is low, budget
            assert (budget["workers"], budget["reason"]) == (workers, reason), budget
            if state == "critical":
                result = execute(binary.with_name("agenticos"), "--mcp", "--allow",
                                 "system_pressure", stdin=query)
                report = json.loads(result.splitlines()[-1])["result"]["structuredContent"]
                assert report["agent_dispatch"] == budget
                assert "host_thermal_state critical" in report["stdout"]
                assert "host_low_power true" in report["stdout"]
                rows = execute(binary, "read", "local", "--memory", "--ui-events")
                assert "1 / 4" in rows and "thermal" in rows, rows
            print(state, low, workers, reason, flush=True)


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve(strict=True))
