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
assert bindings["document-comment"] == "Ctrl+/"
assert bindings["document-trim-end"] == "Ctrl+Shift+J"
hits = call("find_keyboard_shortcuts", query="document-insert")["shortcuts"]
assert {hit["id"] for hit in hits} == {"document-insert-above", "document-insert-below"}
state = call(position)
assert state == json.loads(subprocess.check_output([binary, "--editor-position", "--json"]))
if os.getenv("AOS_EDITOR_ORDER_SMOKE"):
    assert state["selected_lines"] == 4
    for query, expected in [("編輯器自然排序", lines), ("編輯器移除重複行", lines), ("sort selected lines", lines),
                            ("移除重複行", "text_lines")]:
        result = json.loads(subprocess.check_output([binary, "--find-tools", query, "--json", "--limit", "1"]))
        assert result["matches"][0]["tool"]["name"] == expected, (query, result)
    for action, key in [("natural-asc", "1"), ("natural-desc", "2"), ("sort-asc", "U"), ("sort-desc", "D"), ("unique", "B"), ("reverse", "R")]:
        assert bindings["document-" + action] == "Ctrl+Shift+" + key
        for via_cli in (False, True):
            token = state["edit_token"]
            if via_cli:
                result = json.loads(subprocess.check_output([binary, "--editor-lines", action, token]))
            else:
                result = call(lines, action=action, edit_token=token)
            assert result["selected_lines"] == (3 if action == "unique" else 4), result
            call(lines, ok=False, action=action, edit_token=token)
            state = call(lines, action="undo", edit_token=result["edit_token"])
            assert state["document_bytes"] == 7 and state["selected_lines"] == 4
    print("排序、反轉、去重、過期代碼和復原的 CLI 與 MCP 測試通過")
    raise SystemExit
assert state["document_lines"] == 3 and state["dirty"] and state["path"] is None
first = state["edit_token"]
assert len(first) == 32
for action, delta in [("toggle-comment", 3), ("trim-end", -3)]:
    before = state
    changed = call(lines, action=action, edit_token=before["edit_token"])
    assert changed["document_bytes"] == before["document_bytes"] + delta
    call(lines, ok=False, action=action, edit_token=before["edit_token"])
    state = call(lines, action="undo", edit_token=changed["edit_token"])
    assert state["document_bytes"] == before["document_bytes"]
    changed = json.loads(subprocess.check_output([binary, "--editor-lines", action, state["edit_token"]]))
    assert changed["document_bytes"] == before["document_bytes"] + delta
    state = call(lines, action="undo", edit_token=changed["edit_token"])
    assert state["document_bytes"] == before["document_bytes"]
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
