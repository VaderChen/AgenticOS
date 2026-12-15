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


shortcuts = json.loads(subprocess.check_output([binary, "--shortcuts", "list", "--json"]))["shortcuts"]
bindings = {item["id"]: item["keys"] for item in shortcuts}
assert bindings["document-insert-above"] == "Ctrl+Shift+Enter"
assert bindings["document-insert-below"] == "Ctrl+Enter"
assert bindings["document-indent"] == "Ctrl+]" and bindings["document-outdent"] == "Ctrl+["
hits = call("find_keyboard_shortcuts", query="document-insert")["shortcuts"]
assert {hit["id"] for hit in hits} == {"document-insert-above", "document-insert-below"}
state = call(position)
assert state == json.loads(subprocess.check_output([binary, "--editor-position", "--json"]))
assert state["document_lines"] == 3 and state["dirty"] and state["path"] is None
first = state["edit_token"]
assert len(first) == 32
for action, count, line in [
    ("insert-above", 4, 1), ("undo", 3, 1), ("insert-below", 4, 2), ("undo", 3, 1),
    ("indent", 3, 1), ("outdent", 3, 1),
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
for action, line in [("insert-above", 2), ("insert-below", 3)]:
    old = state
    state = call(lines, action=action, edit_token=old["edit_token"])
    assert (state["line"], state["column"], state["document_lines"]) == (line, 3, 4), state
    call(lines, ok=False, action=action, edit_token=old["edit_token"])
    state = call(lines, action="undo", edit_token=state["edit_token"])
    assert state["document_bytes"] == old["document_bytes"] and state["line"] == 2
call(lines, ok=False, action="save", edit_token=state["edit_token"])
assert state == call(position)
print("editor-agent-ok")
