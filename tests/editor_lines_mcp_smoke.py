"""僅供原生編輯器測試程序在獨立容器內呼叫。"""
import json
import os
import subprocess

assert os.environ.get("AOS_EDITOR_AGENT_SMOKE") == "1"
binary = "/opt/agenticos/agenticos"
position = "desktop_text_position"
lines = "desktop_text_lines"


def call(op, ok=True, **args):
    calls = [
        dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params=dict(name=op, arguments=args)),
    ]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **c)) + "\n" for c in calls)
    out = subprocess.check_output([binary, "--mcp", "--allow", op], text=True, input=wire, timeout=5)
    assert "測試草稿" not in out
    result = json.loads(out.splitlines()[-1])["result"]
    assert result["isError"] == (not ok), result
    if ok:
        return result["structuredContent"]


state = call(position)
assert state == json.loads(subprocess.check_output([binary, "--editor-position", "--json"]))
assert state["document_lines"] == 3 and state["dirty"] and state["path"] is None
first = state["edit_token"]
assert len(first) == 32
for action, count, line in [
    ("join", 2, 1), ("undo", 3, 1), ("redo", 2, 1), ("undo", 3, 1),
    ("move-down", 3, 2), ("move-up", 3, 1), ("copy-down", 4, 2),
    ("delete", 3, 2), ("copy-up", 4, 2), ("delete", 3, 2),
]:
    old = state["edit_token"]
    state = call(lines, action=action, edit_token=old)
    assert state["document_lines"] == count and state["line"] == line, (action, state)
    assert state["edit_token"] and state["edit_token"] != old
    if action == "undo":
        call(lines, ok=False, action="delete", edit_token=first)
        assert state == call(position)
call(lines, ok=False, action="save", edit_token=state["edit_token"])
assert state == call(position)
print("editor-agent-ok")
