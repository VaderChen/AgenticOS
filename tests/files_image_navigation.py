"""驗證看圖程式與 Agent 共用的相鄰圖片查詢。"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


TOOL = "host_image_neighbors"


def check_mcp(binary, path, expected, deferred):
    command = [binary, "--mcp", "--allow", TOOL]
    if deferred:
        command.append("--defer-tools")
    requests = [
        dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"),
    ]
    for i, target in enumerate([path, "relative.png", path.parent / "missing" / "x.jpg"], 2):
        params = dict(name=TOOL, arguments=dict(path=str(target)))
        if deferred:
            params = dict(name="agenticos.call", arguments=params)
        requests.append(dict(id=i, method="tools/call", params=params))
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg))+"\n" for msg in requests)
    raw = subprocess.check_output(command, input=wire, text=True, timeout=30)
    results = {r["id"]: r["result"] for r in map(json.loads, raw.splitlines())}
    assert not results[2]["isError"] and results[2]["structuredContent"] == expected, results[2]
    assert results[3]["isError"] and results[4]["isError"], results


def check(binary):
    for text in ("上一張照片", "next image", "次の画像", "이전 사진"):
        result = subprocess.check_output([binary, "--find-tools", text, "--limit", "1", "--json"], text=True)
        assert json.loads(result)["matches"][0]["tool"]["name"] == TOOL, result

    def query(path, direction="next"):
        return json.loads(subprocess.check_output(
            [binary, "--files", "image-" + direction, path]
        ))

    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory).resolve()
        first = root / "相片 2.jpeg"
        last = root / "相片 10.WEBP"
        for path in (first, last, root / ".hidden.jpg", root / "相片 3.txt"):
            path.touch()
        (root / "相片 4.png").symlink_to(first)
        (root / "相片 5.gif").mkdir()
        assert query(first, "previous") is None
        assert query(first) == {"path": str(last)}
        assert query(last) is None
        assert query(first, "neighbors") == dict(position=1, total=2, previous=None, next={"path": str(last)})
        first.unlink()
        assert query(first, "neighbors") == dict(position=None, total=1, previous=None, next={"path": str(last)})
        assert query(first) == {"path": str(last)}
        assert query(last, "previous") is None
        special = root / "相片 7\n測試.svg"
        special.touch()
        assert query(last, "previous") == {"path": str(special)}
        raw = os.fsencode(root) + b"/\xff.bmp"
        with open(raw, "wb"):
            pass
        assert bytes.fromhex(query(last)["path_hex"]) == raw
        summary = query(last, "neighbors")
        assert summary == dict(position=2, total=3, previous={"path": str(special)}, next=query(last))
        for deferred in (False, True):
            check_mcp(binary, last, summary, deferred)
        print("四語工具搜尋、一般與按需 MCP、失效路徑及圖片位置通過")
        print("相鄰圖片 CLI 篩選、刪除、換行與非 UTF-8 路徑通過")


if __name__ == "__main__":
    check(sys.argv[1])
