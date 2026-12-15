"""隔離的 Linux 桌面測試，使用實際桌面通訊和模擬遠端影格。"""
import json
import os
import re
import subprocess
import sys
from contextlib import contextmanager

cli, desktop, fonts = sys.argv[1:]
assert os.getuid() != 0 and os.environ.get("AOS_YOURDESK_SMOKE") == "1"


@contextmanager
def serve(mode):
    with subprocess.Popen([desktop, fonts, mode], stdout=subprocess.PIPE, text=True) as process:
        try:
            assert process.stdout.readline().strip() == "ready"
            yield
        finally:
            process.terminate()


def run(*args, data="", ok=True):
    result = subprocess.run([cli, *args], input=data, text=True, timeout=8, capture_output=True)
    assert (result.returncode == 0) == ok, (args, result.stderr)
    return result.stdout


def mcp(tool, deferred=False, fail=False, **arguments):
    name = "desktop_yourdesk_" + tool
    args = ["--mcp", "--allow", name]
    call = dict(name=name, arguments=arguments)
    if deferred:
        args.append("--defer-tools")
        call = dict(name="agenticos.call", arguments=call)
    req = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
           dict(method="notifications/initialized"), dict(id=2, method="tools/call", params=call)]
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **r))+"\n" for r in req)
    result = json.loads(run(*args, data=wire).splitlines()[-1])["result"]
    assert result["isError"] == fail, result
    return result.get("structuredContent")


tools = run("--find-tools", "app:utilities.yourdesk", "--limit", "32")
for key in ("device_id", "status", "benchmark", "view", "display", "sites", "site_search", "site_save", "site_group", "site_ungroup", "site_first", "site_remove"):
    assert "desktop_yourdesk_" + key in tools, tools
if os.environ.get("AOS_YD_APPLE_CODEC"):
    assert "VideoToolbox" in tools and "HEVC" in tools
    with serve("--api"):
        status = json.loads(run("--yourdesk", "status"))
        assert status["decoder"] == "VideoToolbox" and status["codec"] == "HEVC", status
        assert status == mcp("status") == mcp("status", True)
        print("HEVC 與 VideoToolbox 的 CLI、直接與延遲 MCP 回報一致")
    sys.exit(0)
with serve("--api"):
    initial = json.loads(run("--yourdesk", "status"))
    assert initial["state"] == "connected" and initial["display_count"] == 2, initial
    # 檢視器有影像不代表本機正在接受連線。
    assert initial["host_state"] == "off" and initial["host_mode"] == "none", initial
    assert initial["decoder"] == "CPU" and initial["codec"] == "JPEG" and initial["host_encoder"] is None, initial
    assert mcp("status", True) == initial
    assert initial["width"] == 1280 and initial["height"] == 720
    assert initial["mode"] == "fit" and initial["display"] == 1
    assert not ({"address", "password", "pixels", "device_id"} & initial.keys())
    if os.environ.get("AOS_YOURDESK_BENCHMARK") == "1":
        for report in (json.loads(run("--yourdesk", "benchmark")), mcp("benchmark"), mcp("benchmark", True)):
            assert (report["width"], report["height"], report["frames"]) == (1280, 720, 30)
            for key in ("cpu", "auto", "direct_xrgb", "cpu_conversion"):
                path = report[key]
                assert path["encoder"] in ("CPU", "NVENC", "VA-API")
                assert path["decoder"] in ("CPU", "NVDEC", "VA-API")
                assert path["conversion"] in ("CPU", "VA-API VPP")
                if path["decoder"] != "VA-API" or key == "cpu_conversion":
                    assert path["conversion"] == "CPU"
                assert min(path[k] for k in ("encode_us", "decode_us", "encoded_bytes")) > 0
        run("--yourdesk", "benchmark", "extra", ok=False)
    if os.environ.get("AOS_YOURDESK_STATUS_ONLY") == "1":
        assert mcp("status") == initial
        print("YourDesk 控制端連線、被控端關閉，CLI、直接與延遲 MCP 一致")
        sys.exit(0)
    engine = "/opt/agenticos/yourdesk/agenticos-yourdesk"
    uid = subprocess.check_output([engine, "--device-id"], text=True, timeout=5).strip()
    assert re.fullmatch(r"YD(-[A-Z2-7]{4}){5}", uid)
    assert json.loads(run("--yourdesk", "device-id")) == {"device_id": uid}
    assert mcp("device_id") == mcp("device_id", True) == {"device_id": uid}
    run("--yourdesk", "device-id", "extra", ok=False)
    assert mcp("site_save", address=uid.lower(), label="配對站台")["count"] == 1
    assert mcp("site_search", True, query=uid.lower())["sites"] == [{"address": uid, "label":"配對站台"}]
    assert json.loads(run("--yourdesk","remove",uid))["count"] == 0
    assert mcp("status") == initial
    assert mcp("sites") == {"sites":[]}
    name = r'開發 "一" \ 測試'
    assert mcp("site_save", True, address="[2001:db8::3]:47823", label=name)["count"] == 1
    assert json.loads(run("--yourdesk","sites"))["sites"] == [{"address":"2001:db8::3","label":name}]
    assert mcp("site_search", query="開發") == json.loads(run("--yourdesk","sites","DB8"))
    assert mcp("site_search", True, query="測試")["sites"][0]["label"] == name
    assert mcp("site_search", query="不存在") == {"sites":[]}
    run("--yourdesk","sites","bad\tquery",ok=False)
    run("--yourdesk","save","2001:0db8::3","主機")
    assert mcp("sites", True)["sites"] == [{"address":"2001:db8::3","label":"主機"}]
    run("--yourdesk","save","192.0.2.7","工作站")
    group = r'開發 "Lab" \\ A'
    assert mcp("site_group", True, address="192.0.2.7:47823", label=group)["count"] == 2
    run("--yourdesk","group","2001:db8::3",group)
    assert len(mcp("site_search", query="lab")["sites"]) == 2
    run("--yourdesk","save","192.0.2.7","工作站二")
    assert mcp("sites")["sites"][1]["group"] == group
    mcp("site_group", address="192.0.2.7", label="字"*17, fail=True)
    mcp("site_group", address="192.0.2.8", label="其他", fail=True)
    run("--yourdesk","ungroup","192.0.2.7")
    assert mcp("site_search", query="lab")["sites"] == [{"address":"2001:db8::3","label":"主機","group":group}]
    assert mcp("site_ungroup", address="2001:db8::3")["count"] == 2
    assert mcp("site_search", query="lab")["sites"] == []
    assert mcp("site_first", True, address="192.0.2.7:47823")["count"] == 2
    assert mcp("sites")["sites"][0]["label"] == "工作站二"
    mcp("site_first", address="192.0.2.8", fail=True)
    run("--yourdesk","first","2001:db8::3")
    assert mcp("sites")["sites"][0]["label"] == "主機"
    assert mcp("site_first",address="2001:db8::3")["count"] == 2
    assert mcp("site_remove",address="192.0.2.7")["count"] == 1
    mcp("site_save",address="not-an-ip",label="無效",fail=True)
    run("--yourdesk","save","192.0.2.1","a\tb",ok=False)
    assert mcp("site_remove",address="2001:db8::3")["count"] == 0
    assert mcp("status") == initial
    assert not initial["fullscreen"]
    assert mcp("view", True, action="fullscreen")["fullscreen"]
    assert json.loads(run("--yourdesk", "fullscreen"))["fullscreen"]
    assert mcp("view", True, action="native")["mode"] == "native"
    assert json.loads(run("--yourdesk", "native"))["mode"] == "native"
    assert mcp("status")["fullscreen"]
    assert not mcp("view", action="windowed")["fullscreen"]
    assert mcp("view", action="fit")["mode"] == "fit"
    assert mcp("view", action="refresh")["refresh_requested"]
    for bad in ("0", "01", "3", "65536", "+1", "2:1"):
        run("--yourdesk", "display", bad, ok=False)
    mcp("display", display="3", fail=True)
    assert mcp("display", True, display="2")["pending"] == 2
    state = mcp("status", True)
    assert state["display"] == 1 and state["pending"] == 2
    run("--yourdesk", "display", "1", ok=False)
with serve("--locked"):
    run("--yourdesk","device-id",ok=False)
    mcp("device_id", fail=True)
    mcp("device_id", True, fail=True)
    run("--yourdesk", "status", ok=False)
    mcp("view", action="native", fail=True)
    mcp("sites", fail=True)
    run("--yourdesk","save","192.0.2.1","鎖定",ok=False)
print("YourDesk 裝置 ID、常用站台、工具探索、CLI、MCP、延遲呼叫、切換等待與鎖定桌面測試通過")
