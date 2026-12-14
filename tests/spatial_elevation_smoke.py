"""以隔離的帳號目錄核對 MCP、CLI 與空間音訊測試頁共用的設定。"""
import json
import os
import subprocess
import sys
import tempfile

binary = sys.argv[1] if len(sys.argv) > 1 else "target/debug/agenticos"
with tempfile.TemporaryDirectory() as home:
    def run(*args, data=""):
        return subprocess.check_output([binary, *args], env={**os.environ, "HOME": home},
                                       input=data, text=True)

    def rpc(number, method, params):
        return json.dumps(dict(jsonrpc="2.0", method=method, params=params,
                               **({"id": number} if number else {})))

    def height(degrees):
        lines = [rpc(1, "initialize", {"protocolVersion": "2025-11-25"}),
                 rpc(None, "notifications/initialized", {}),
                 rpc(2, "tools/call", {"name": "spatial_elevation",
                                       "arguments": {"degrees": str(degrees)}})]
        return json.loads(run("--mcp", data="\n".join(lines) + "\n").splitlines()[-1])["result"]

    def measure(speaker):
        data = json.dumps({"op": "measure", "route": "preview", "speaker": speaker})
        return json.loads(run("--audio-spatial", "--ui", data=data))

    assert height("current")["structuredContent"]["elevation"] == 0
    bass = measure("lfe")["left"]
    curves = set()
    for step in (-20, -10, 0, 10, 20):
        assert height(step)["structuredContent"]["elevation"] == step
        assert json.loads(run("--audio-spatial", "elevation"))["elevation"] == step
        reading = measure("fl")
        assert reading["elevation"] == step
        curves.add(tuple(reading["left"]))
        assert measure("lfe")["left"] == bass
    assert len(curves) == 5
    labels = ["高", "稍高", "標準", "稍低", "低"]
    for name, degrees in zip(labels, (20, 10, 0, -10, -20)):
        saved = height(name)["structuredContent"]
        assert saved["label"] == name and saved["elevation"] == degrees and saved["levels"] == labels
        assert saved["available"] == [-20, -10, 0, 10, 20]
        assert json.loads(run("--audio-spatial", "elevation")) == saved
    assert json.loads(run("--audio-spatial", "elevation", "高"))["elevation"] == 20
    assert height(9)["isError"]
    assert measure("fl")["elevation"] == 20
    run("--audio-spatial", "elevation", "-10")
    assert height("current")["structuredContent"]["elevation"] == -10
    print("五階高度、重新啟動、低頻不變與無效設定拒絕通過")
