"""僅在隔離的 Linux 容器內啟動桌面及測試檔案。"""
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

cli, desktop = sys.argv[1:]
assert os.getuid() and os.environ.get("AOS_FILES_EXTENSION_SELECTION_SMOKE") == "1"
name = "desktop_file_selection"


def mcp(action, deferred=False, error=False):
    call = dict(name=name, arguments=dict(action=action))
    args = [cli, "--mcp", "--allow", name]
    if deferred:
        args.append("--defer-tools")
        call = dict(name="agenticos.call", arguments=call)
    messages = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized"), dict(id=2, method="tools/call", params=call)]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg))+"\n" for msg in messages)
    result = json.loads(subprocess.check_output(args, input=wire, text=True, timeout=6).splitlines()[-1])["result"]
    assert result["isError"] == error, result
    return result.get("structuredContent")


assert name in subprocess.check_output([cli, "--find-tools", "選取相同副檔名"], text=True)
with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    for filename in ("report.2.csv", "report.10.CSV", "other.txt", ".hidden.csv", "README"):
        (root / filename).touch()
    anchor = "report.2.csv"

    def select(hidden=False):
        args = [cli, "--files", "--ui", *([] if hidden else ["--hide-dotfiles"]),
                "--sort", "natural:desc", "select-extension", directory, anchor]
        return subprocess.check_output(args, text=True).splitlines()

    assert select()[0] == "N\t2"
    assert [bytes.fromhex(line).decode() for line in select()[1:]] == ["report.10.CSV", anchor]
    assert select(True)[0] == "N\t3"
    for i in range(1023):
        (root / f"{i}.csv").touch()
    assert select() == ["E\tselection_limit"]

with subprocess.Popen([desktop, os.environ["HOME"]], stdout=subprocess.PIPE, text=True,
                      env=dict(os.environ, AOS_SELECTION_MCP="1")) as proc:
    try:
        ready = proc.stdout.readline().split()
        assert ready and ready[0] == "ready", ready
        count = int(ready[1])
        assert mcp("info")["selected_count"] == 1
        assert mcp("same-extension", True)["pending"]
        assert mcp("info") == dict(selected_count=count, selection_mode=False, pending=False)
        mcp("same-extension", error=True)
        assert mcp("invert")["pending"]
        assert mcp("info", True)["selected_count"] == 4
        assert mcp("clear")["selected_count"] == 0
        assert mcp("all")["pending"]
        assert mcp("info")["selected_count"] == count + 4
        assert mcp("on")["selection_mode"] and not mcp("off")["selection_mode"]
    finally:
        proc.terminate()
print("檔案排序、隱藏檔、上限、選取狀態及 MCP 兩種模式通過")
