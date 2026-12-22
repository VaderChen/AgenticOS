"""核對個人資料工具在一般 MCP、CLI 規格及批次預檢中的讀寫和版本要求。"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

queries = {"shopping_query", "packing_query", "occasion_query", "habit_query", "daybook_query", "lending_query", "inventory_query", "task_query", "contacts_query", "calendar_query",
           "calendar_availability", "calendar_import_preview"}
previews = {"lending_history", "inventory_pick", "inventory_count_preview", "contacts_merge_preview"}
additions = {"shopping_list_create", "shopping_add", "packing_trip_create", "packing_add", "occasion_create", "habit_create", "lending_create", "inventory_create", "task_create", "contacts_create", "calendar_create", "calendar_import"}
modifications = {
    f"{app}_{action}" for app in ("shopping", "shopping_list", "packing", "packing_trip", "occasion", "habit", "lending", "inventory", "task", "contacts", "calendar")
    for action in ("update", "delete")
} | {"shopping_mark", "packing_mark", "habit_mark", "lending_return", "lending_undo_return", "inventory_withdraw", "inventory_count", "contacts_merge"}
tools = sorted(queries | previews | additions | modifications)


def run(*args, text=""):
    return subprocess.run([sys.argv[1], *args], text=True, input=text, capture_output=True,
                          check=True, timeout=30, env=env).stdout


with tempfile.TemporaryDirectory() as home:
    env = dict(os.environ, HOME=home, XDG_DATA_HOME=home)
    calls = [
        dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/list", params={}),
    ]
    payload = "".join(json.dumps(dict(jsonrpc="2.0", **call))+"\n" for call in calls)
    reply = run("--mcp", "--allow", ",".join(tools), "--page-size", "64", text=payload)
    published = {t["name"]: t for t in json.loads(reply.splitlines()[-1])["result"]["tools"]}
    assert set(published) == set(tools)
    for name in tools:
        flags = dict(readOnlyHint=name in queries | previews, destructiveHint=name in modifications,
                     openWorldHint=False)
        assert published[name]["annotations"] == flags, name
        assert json.loads(run("--local-tool", "--describe", name))["annotations"] == flags, name
    for start in range(0, len(tools), 16):
        names = tools[start:start+16]
        for request in ("{}", '{"revision":"test"}', '{"revision":"test","op":"contacts_merge"}'):
            batch = [dict(name=name, arguments={"request": request}) for name in names]
            result = json.loads(run("--local-tool", "--check-batch", text=json.dumps({"calls": batch})))
            assert not result["dispatched"] and len(result["results"]) == len(names)
            for name, row in zip(names, result["results"]):
                valid = '"op"' not in request and (name in queries or request != "{}")
                assert row["tool"] == name and row["schema_valid"] == valid, (name, row)
    assert not list(Path(home).rglob("*.json"))
    print(f"{len(tools)} 個工具的 MCP 與 CLI 標註、唯讀範圍、版本要求及禁止覆寫操作一致，未寫入資料")
