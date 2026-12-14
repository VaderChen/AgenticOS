"""在暫存活頁簿核對 MCP 只填空白的預覽與更新。"""
from pathlib import Path
import json
import subprocess
import sys
import tempfile

from spreadsheet_paste_smoke import command


def check(folder):
    path = folder / "分區.xlsx"
    edits = [dict(sheet=0, row=i, column=1, input=value)
             for i, value in [(1,"北"), (3,"南"), (5,"=B5+2")]]
    command("save", "-", path, edits=edits)
    revision = command("read", path)["revision"]
    fill = dict(sheet=0, row=1, bottom=6, column=1, right=1, direction="down", blanks_only=True)
    args = dict(path=str(path), request=json.dumps(dict(revision=revision, fill=fill)))
    requests = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized")]
    for i,name in enumerate(["spreadsheet_read","spreadsheet_update"], 2):
        requests.append(dict(id=i, method="tools/call", params=dict(name=name, arguments=args)))
    data = "".join(json.dumps(dict(jsonrpc="2.0", **r))+"\n" for r in requests)
    raw = subprocess.check_output([sys.argv[1],"--mcp","--allow","spreadsheet_read,spreadsheet_update"],
                                  text=True, input=data, timeout=60)
    results = {r["id"]:r["result"] for r in map(json.loads, raw.splitlines())}
    assert not results[2]["isError"] and not results[3]["isError"], results
    changes = results[2]["structuredContent"]["filled"]["changes"]
    assert len(changes) == 3, changes
    assert results[3]["structuredContent"]["saved"]
    cells = command("read",path)["cells"]
    assert [r[0]["input"].lstrip("'") for r in cells[:6]] == ["北","北","南","南","=B5+2","=B6+2"]
    print("MCP 只填空白預覽、更新與公式回讀通過")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder:
        check(Path(folder))
