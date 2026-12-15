"""在隔離測試桌面驗證相同路徑分頁的識別、移動、切換與失效。"""
import json
import os
import subprocess
import sys

cli = sys.argv[1]
assert os.getuid() != 0 and os.environ.get("AOS_FILES_ID_SMOKE") == "1"


def command(*args, fail=False):
    run = subprocess.run([cli, "--file-tabs", *args], capture_output=True, text=True, timeout=10)
    assert (run.returncode != 0) == fail, (args, run.stdout, run.stderr)
    return json.loads(run.stdout) if run.stdout and not fail else None


def mcp(name, deferred=False, fail=False, **args):
    cmd = [cli, "--mcp", "--allow", name]
    call = dict(name=name, arguments=args)
    if deferred:
        cmd.append("--defer-tools")
        call = dict(name="agenticos.call", arguments=call)
    rows = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized"), dict(id=2, method="tools/call", params=call)]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **row))+"\n" for row in rows)
    out = subprocess.check_output(cmd, input=wire, text=True, timeout=12)
    response = json.loads(out.splitlines()[-1])["result"]
    assert response["isError"] == fail, response
    return response.get("structuredContent")


host = subprocess.Popen(["/host", os.environ["HOME"]], stdout=subprocess.PIPE, text=True)
try:
    assert host.stdout.readline().strip() == "ready"
    for term, tool in [("複製檔案管理員分頁", "file_duplicate_tab"),
                       ("切換檔案管理員分頁", "file_focus_tab"),
                       ("reorder file manager tabs", "file_place_tab")]:
        out = subprocess.check_output([cli, "--find-tools", term, "--limit", "1", "--json"], text=True)
        assert json.loads(out)["matches"][0]["tool"]["name"] == tool, out
    original, = command("--json")["tabs"]
    first = original["tab_id"]
    duplicate = mcp("file_duplicate_tab", deferred=True, tab_id=first)
    second = duplicate["tab_id"]
    assert second != first and duplicate["source_tab_id"] == first and duplicate["position"] == 2
    a, b = mcp("file_manager_tabs")["tabs"]
    assert a["directory"] == b["directory"] and b["active"] and not a["active"]
    assert mcp("file_place_tab", tab_id=first, position="2")["active"] is False
    assert command("focus", second, "--json")["position"] == 1
    assert mcp("file_focus_tab", deferred=True, tab_id=first)["position"] == 2
    b, a = command("--json")["tabs"]
    assert a["active"] and a["tab_id"] == first and b["tab_id"] == second
    command("move-id", first, "8", "--json", fail=True)
    command("focus", "123", "--json", fail=True)
    assert command("--json")["tabs"] == [b, a]
    command("close", "1")
    command("reopen")
    mcp("file_focus_tab", tab_id=second, fail=True)
    active = command("--json")["tabs"]
    assert len(active) == 2 and all(tab["tab_id"] != second for tab in active)
    assert command("move-id", first, "1", "--json")["position"] == 1
    assert command("duplicate-id", first, "--json")["position"] == 2
    print("同路徑分頁、保留焦點、失效 ID、CLI 與直接及按需 MCP 通過")
finally:
    host.terminate()
    host.wait(timeout=5)
