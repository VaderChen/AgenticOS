"""只連接 aquarium_smoke.c 建立的暫存桌面，驗證 MCP 與 CLI 共用狀態。"""
import json
from pathlib import Path
import subprocess
import sys

binary = sys.argv[1]
control = "desktop_control_screen_saver"
status = "screen_saver"


def invoke(name, allow=None, fail=False, **arguments):
    calls = [
        dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params=dict(name=name, arguments=arguments)),
    ]
    data = "".join(json.dumps(dict(jsonrpc="2.0", **call)) + "\n" for call in calls)
    output = subprocess.check_output([binary, "--mcp", "--allow", allow or name],
                                     input=data, text=True, timeout=5)
    reply = json.loads(output.splitlines()[-1])
    if fail:
        assert "error" in reply or reply["result"]["isError"], reply
        return
    assert not reply["result"]["isError"], reply
    return reply["result"]["structuredContent"]


def change(action, scene, minutes="keep", **options):
    return invoke(control, action=action, scene=scene, minutes=minutes, **options)


assert Path("/tmp/ready").exists() and Path("/tmp/screen-saver.conf").exists()
before = invoke(status)
assert before["minutes"] == 1 and before["screen_saver"] == "marine"
change("set", "off", allow=status, fail=True)
change("wallpaper", "marine", "10", fail=True)
change("set", "marine", "7", fail=True)
assert invoke(status) == before
assert change("set", "freshwater", "10")["minutes"] == 10
assert change("wallpaper", "marine")["screen_saver"] == "freshwater"
assert change("preview", "marine")["playing"] == "marine"
live = json.loads(subprocess.check_output([binary, "--screen-saver", "--json"]))
assert live == invoke(status)
assert live["active"] and live["playing"] == "marine" and live["max_fps"] == 30
assert not change("preview", "off")["active"]
assert change("set", "off")["minutes"] == 10
assert change("wallpaper", "off")["wallpaper"] == "off"
print("MCP 權限、選項驗證、設定保留、預覽、停止及 CLI 狀態一致性通過")
