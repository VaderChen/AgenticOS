"""使用正式 Office 引擎驗證直接與按需 MCP 的圖文預覽。"""
import base64
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

binary = sys.argv[1]


def office(action, *paths, **args):
    return json.loads(subprocess.check_output(
        [binary, "--office", action, *paths, "--stdin"],
        input=json.dumps(args).encode(), timeout=60))


def mcp(name, args, deferred=False, allowed="office_read"):
    options = ["--defer-tools"] if deferred else []
    messages = [
        dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params=dict(name=name, arguments=args)),
    ]
    raw = "".join(json.dumps(dict(jsonrpc="2.0", **m))+"\n" for m in messages)
    out = subprocess.check_output([binary, "--mcp", "--allow", allowed, *options],
                                  input=raw, text=True, timeout=60)
    return json.loads(out.splitlines()[-1])["result"]


for query in ["預覽段落排序", "取得 Word 縮圖", "PowerPoint thumbnails", "スライドのサムネイル", "슬라이드 썸네일"]:
    result = mcp("agenticos.search", dict(query=query), True, "office_read,office_update,spreadsheet_read")
    tools = result["structuredContent"]["tools"]
    assert [t["name"] for t in tools] == ["office_read"], tools
    assert "preview_only" in tools[0]["description"]
    hidden = mcp("agenticos.search", dict(query=query), True, "office_update,spreadsheet_read")
    assert not hidden["structuredContent"]["tools"]
print("四語縮圖搜尋與允許清單通過")

with tempfile.TemporaryDirectory() as folder:
    for kind in ("pptx", "docx"):
        path = Path(folder) / ("檢查." + kind)
        office("save", kind, path, append=["甲", "乙", "丙"] if kind == "pptx" else [str(n) for n in range(160)])
        before = path.read_bytes()
        call = dict(path=str(path), request="{}")
        plain = mcp("office_read", call)
        assert not plain["isError"] and len(plain["content"]) == 1
        assert json.loads(plain["content"][0]["text"]) == plain["structuredContent"]
        if kind == "docx":
            params = dict(offset=24, revision=plain["structuredContent"]["revision"], prefetch_blocks=True)
            args = dict(call, request=json.dumps(params))
            fetched = mcp("office_read", args)
            assert not fetched["isError"]
            assert fetched == mcp("agenticos.call", dict(name="office_read", arguments=args), True)
            assert fetched["structuredContent"] == office("read", path, **params)
            assert [b["offset"] for b in fetched["structuredContent"]["block_batches"]] == [48, 72, 96]
            print("Word 後續段落直接與按需 MCP、CLI 一致")
        else:
            assert mcp("office_read", dict(call, request='{"prefetch_blocks":true}'))["isError"]
        request = dict(preview=True, preview_only=True, revision=plain["structuredContent"]["revision"],
                       part=2 if kind == "pptx" else 1, page=2, preview_pages=[3, 999, 1])
        cli = office("read", path, **request)
        call["request"] = json.dumps(request)
        direct = mcp("office_read", call)
        deferred = mcp("agenticos.call", dict(name="office_read", arguments=call), True)
        assert direct == deferred and not direct["isError"]
        assert direct["structuredContent"] == cli
        content = direct["content"]
        assert len(content) == 4 and content[0]["type"] == "text"
        meta = json.loads(content[0]["text"])
        pages = [meta] + meta["preview_pages"]
        assert [p["preview"]["page"] for p in pages] == [2, 3, 1]
        for i, page in enumerate(pages, 1):
            preview = page["preview"]
            assert preview.pop("image_index") == i and "png" not in preview
            image = content[i]
            assert image["type"] == "image" and image["mimeType"] == "image/png"
            assert base64.b64decode(image["data"], validate=True).startswith(b"\x89PNG\r\n\x1a\n")
            preview["png"] = image["data"]
        assert meta == cli and path.read_bytes() == before
        def compact(value):
            return json.dumps(value, ensure_ascii=False, separators=(",", ":"))
        old = dict(direct, content=[dict(type="text", text=compact(cli))])
        print(kind, "圖文逐頁比對通過，文字位元組", len(compact(cli).encode()),
              "降至", len(content[0]["text"].encode()), "完整回覆位元組",
              len(compact(old).encode()), "改為", len(compact(direct).encode()))
        small = dict(request, preview_max_edge=256)
        call["request"] = json.dumps(small)
        tiny = mcp("office_read", call)
        assert tiny == mcp("agenticos.call", dict(name="office_read", arguments=call), True)
        assert not tiny["isError"] and tiny["structuredContent"] == office("read", path, **small)
        info = json.loads(tiny["content"][0]["text"])
        items = [info] + info["preview_pages"]
        assert [item["preview"]["page"] for item in items] == [2, 3, 1]
        for i, item in enumerate(items, 1):
            preview = item["preview"]
            assert preview["image_index"] == i
            png = base64.b64decode(tiny["content"][i]["data"], validate=True)
            dims = struct.unpack(">II", png[16:24])
            assert dims == (preview["width"], preview["height"]) and max(dims) == 256
        sizes = [len(compact(r).encode()) for r in (direct, tiny)]
        assert sizes[1] < sizes[0]
        print(kind, "三頁 MCP 完整回覆位元組，預設與縮圖", *sizes)
        for edge in (0, 95, 921, False, 256.5):
            call["request"] = json.dumps(dict(request, preview_max_edge=edge))
            assert mcp("office_read", call)["isError"]
        call["request"] = json.dumps(dict(preview_max_edge=256))
        assert mcp("office_read", call)["isError"]
        call["request"] = json.dumps(dict(request, preview_only=False, preview_pages=[]))
        editable = mcp("office_read", call)
        assert len(editable["content"]) == 2
        details = json.loads(editable["content"][0]["text"])
        assert details["blocks"] == editable["structuredContent"]["blocks"]
        assert details["preview"]["image_index"] == 1 and "png" not in details["preview"]
        assert editable["content"][1]["data"] == cli["preview"]["png"]
        call["request"] = json.dumps(dict(request, revision="過期"))
        failed = mcp("office_read", call)
        assert failed["isError"] and all(c["type"] == "text" for c in failed["content"])
