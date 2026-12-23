"""核對套件摘要、檔案管理員安裝內容與本機 MCP。參數為 agenticos 執行檔。"""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile


def run(*args, data=b""):
    return subprocess.check_output([sys.argv[1], *args], input=data, timeout=20)


def inspect_mcp(path, deferred):
    params = dict(name="app_package_info", arguments=dict(path=str(path)))
    if deferred:
        params = dict(name="agenticos.call", arguments=params)
    messages = [
        dict(id=1, method="initialize", params=dict(protocolVersion="2025-06-18")),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params=params),
    ]
    data = "".join(json.dumps(dict(jsonrpc="2.0", **m)) + "\n" for m in messages)
    flags = ["--defer-tools"] if deferred else []
    output = run("--mcp", "--allow", "app_package_info", *flags, data=data.encode())
    return {m["id"]: m["result"] for m in map(json.loads, output.splitlines())}[2]


def check(path, manifest):
    raw = (json.dumps(manifest, ensure_ascii=False, indent=2) + "\n").encode()
    path.write_bytes(raw)
    digest = hashlib.sha256(raw).hexdigest()
    expected = {k: manifest[k] for k in ("id", "revision", "name", "category")}
    expected.update(file=path.name, size=len(raw), sha256=digest)
    for deferred in [False, True]:
        response = inspect_mcp(path, deferred)
        assert not response["isError"]
        assert json.loads(response["structuredContent"]["stdout"]) == expected
        assert b"private-content" not in json.dumps(response).encode()
    if sys.platform == "linux":
        assert json.loads(run("--files", "app-info", path)) == expected
        message = run("--files", "--ui", "app-info", path)
        header, name, *rest = message.split(b"\n", 6)
        assert header.decode() == f"A\t{manifest['id']}\t3\t2\t{digest}"
        assert name.decode() == path.name
        assert len(rest) == 5 and rest[-1] == raw
    assert path.read_bytes() == raw


with tempfile.TemporaryDirectory() as directory:
    package = Path(directory).resolve() / "大型範例.AOSAPP"
    manifest = dict(format=1, revision=3, id="example.viewer", category="development",
                    name={"en": "Viewer", "zh-TW": "檢視器"}, fields=[], actions=[])
    script = 'const data = "private-content";\n' * 4096
    html = '<p title="範例">資料</p>\n' * 4096
    check(package, dict(manifest, view=dict(type="web", script=script, html=html)))
    check(package, dict(manifest, view=dict(html=html, type="web", script=script)))
    for invalid in [dict(type="web", html=" \n", script=script),
                    dict(type="web", html=html, script=script + "\0"),
                    dict(type="web", html=html, script=None)]:
        package.write_text(json.dumps(dict(manifest, view=invalid), ensure_ascii=False))
        assert inspect_mcp(package, False)["isError"]
        if sys.platform == "linux":
            assert run("--files", "--ui", "app-info", package) == b"E\tapp_manifest_invalid\n"
    print("本機套件摘要、一般與按需 MCP、無效套件檢查通過")
    if sys.platform == "linux":
        print("檔案管理員交給安裝流程的位元組與原檔相同")
