"""用隔離的 Mac Debug App 比對 RAM、Metal、對話工具、CLI 及持續連線的 MCP。"""
import argparse
import json
import os
from pathlib import Path
import plistlib
import select
import subprocess
import time
from native_smoke_workspace import smoke_workspace


def request(process, index, method, params):
    line = json.dumps(dict(jsonrpc="2.0", id=index, method=method, params=params))
    process.stdin.write(line + "\n")
    process.stdin.flush()
    if not select.select([process.stdout], [], [], 5)[0]:
        raise TimeoutError("顯示 MCP 未回覆")
    response = json.loads(process.stdout.readline())
    assert response["id"] == index and "error" not in response, response
    return response["result"]


def read(process, index):
    result = request(process, index, "tools/call", {"name": "apple_display_settings", "arguments": {}})
    assert not result["isError"] and json.loads(result["content"][0]["text"]) == result["structuredContent"]
    return result["structuredContent"]


def status(executable):
    return json.loads(subprocess.check_output([executable, "--display-status"], timeout=5))


def check_packed(snapshot):
    count = snapshot["webview_packed_count"]
    raw = snapshot["webview_original_bytes"]
    packed = snapshot["webview_packed_bytes"]
    reused = snapshot["webview_reused_bytes"]
    assert 0 <= count <= snapshot["webview_buffers"]
    assert 0 <= packed <= snapshot["webview_buffer_bytes"]
    assert raw >= count * 1024**2 and raw <= count * 1920 * 1200 * 4
    assert raw / 16 <= packed <= raw * 3 / 4
    assert 0 <= reused <= raw and reused % 64 == 0


def check(snapshot, previous, *, hidden=False, trimmed=False):
    assert set(snapshot) == {"width", "height", "published", "presented", "published_1s", "presented_1s",
                             "drawable_width", "drawable_height", "drawable_trims",
                             "gpu_samples_1s", "gpu_p95_us", "gpu_max_us", "gpu_failures",
                             "p95_ms", "longest_ms", "app_footprint_bytes", "metal_allocated_bytes",
                             "framebuffer_slots", "framebuffer_row_bytes", "metal_snapshots", "cpu_snapshots",
                             "framebuffer_active_bytes", "framebuffer_trims", "framebuffer_expansions",
                             "direct_panel_regions", "direct_panel_bytes", "direct_panel_batches", "direct_panel_batch_bytes",
                             "fifo_depth", "fifo_peak", "fifo_presented", "fifo_waits",
                             "framebuffer_bytes", "webview_buffers", "webview_buffer_bytes",
                             "webview_packed_count", "webview_original_bytes", "webview_packed_bytes", "webview_reused_bytes",
                             "webview_metal_bytes", "webview_metal_frames", "webview_frames",
                             "webview_gpu_samples_1s", "webview_gpu_p95_us", "webview_gpu_max_us", "webview_gpu_failures",
                             "webview_row_frames", "webview_payload_bytes", "webview_full_bytes"}
    check_packed(snapshot)
    for key in ("webview_frames", "webview_row_frames", "webview_payload_bytes", "webview_full_bytes"):
        assert snapshot[key] >= previous[key] >= 0
    assert snapshot["webview_row_frames"] <= snapshot["webview_frames"]
    regions, written = snapshot["direct_panel_regions"], snapshot["direct_panel_bytes"]
    assert regions >= previous["direct_panel_regions"] >= 0 and written >= previous["direct_panel_bytes"] >= 0
    assert regions >= 2*snapshot["direct_panel_batches"] >= 2*previous["direct_panel_batches"] >= 0
    assert written >= snapshot["direct_panel_batch_bytes"] >= previous["direct_panel_batch_bytes"] >= 0
    assert written % 4 == 0 and 4 * regions <= written <= 4 * regions * snapshot["width"] * snapshot["height"]
    assert snapshot["webview_payload_bytes"] <= snapshot["webview_full_bytes"]
    assert all(isinstance(v, (int, float)) for v in snapshot.values())
    for key in ("width", "height", "framebuffer_bytes", "framebuffer_row_bytes", "framebuffer_slots"):
        assert snapshot[key] == previous[key] > 0
    for key in ("published", "presented"):
        assert snapshot[key] >= previous[key] > 0
    assert snapshot["app_footprint_bytes"] > 0
    active = snapshot["framebuffer_active_bytes"]
    extra = snapshot["framebuffer_expansions"] - snapshot["framebuffer_trims"]
    assert extra in (0, 1) and active == (1 + extra) * snapshot["framebuffer_bytes"] // 2
    assert snapshot["metal_allocated_bytes"] >= active
    for key in ("framebuffer_trims", "framebuffer_expansions"):
        assert snapshot[key] >= previous[key] >= 0
    assert snapshot["drawable_trims"] >= previous["drawable_trims"] >= 0
    for prefix in ("gpu_", "webview_gpu_"):
        assert snapshot[prefix+"failures"] == previous[prefix+"failures"] == 0
        count = snapshot[prefix+"samples_1s"]
        assert 0 <= count <= 256
        if count:
            assert 0 < snapshot[prefix+"p95_us"] <= snapshot[prefix+"max_us"]
        else:
            assert snapshot[prefix+"p95_us"] == snapshot[prefix+"max_us"] == 0
    assert snapshot["webview_gpu_samples_1s"] <= snapshot["webview_metal_frames"]
    if trimmed:
        assert not snapshot["gpu_samples_1s"] and not snapshot["webview_gpu_samples_1s"]
        assert snapshot["drawable_width"] == snapshot["drawable_height"] == 1
    else:
        for dimension in ("width", "height"):
            assert 1 < snapshot["drawable_" + dimension] <= snapshot[dimension]
    stride = snapshot["framebuffer_row_bytes"]
    assert snapshot["framebuffer_slots"] == 2 and stride >= 4 * snapshot["width"]
    assert snapshot["framebuffer_bytes"] == 2 * stride * snapshot["height"]
    assert 0 <= snapshot["fifo_depth"] <= snapshot["fifo_peak"] <= snapshot["framebuffer_slots"]
    for key in ("metal_snapshots", "cpu_snapshots", "fifo_peak", "fifo_presented", "fifo_waits"):
        assert snapshot[key] >= previous[key] >= 0
    sync_cpu = os.environ.get("AGENTICOS_CPU_FRAME_SYNC") == "1"
    assert snapshot["cpu_snapshots" if sync_cpu else "metal_snapshots"] > 0
    assert snapshot["metal_snapshots" if sync_cpu else "cpu_snapshots"] == 0
    if hidden:
        assert snapshot["webview_buffers"] == snapshot["webview_buffer_bytes"] == snapshot["webview_metal_bytes"] == 0
    else:
        assert snapshot["webview_buffers"] >= 2
        if previous["webview_metal_frames"] > 0:
            assert snapshot["webview_metal_bytes"] > 0
    # 快照最小 256 KiB，1 MiB 畫面的全單色索引最小 64 KiB。
    assert snapshot["webview_buffer_bytes"] >= snapshot["webview_buffers"] * 64 * 1024
    assert 0 <= snapshot["webview_metal_bytes"] <= snapshot["webview_buffer_bytes"]
    assert snapshot["webview_metal_frames"] >= previous["webview_metal_frames"] >= 0


def check_restarted(current, previous):
    assert current["webview_buffers"] >= 2 and current["webview_buffer_bytes"] > 0
    if previous["webview_metal_frames"]:
        assert current["webview_metal_frames"] > previous["webview_metal_frames"]
    else:
        assert current["webview_metal_bytes"] == current["webview_metal_frames"] == 0


def guest_windows(root):
    def sample(name):
        return json.loads((root / f"guest-{name}.json").read_text())

    paused, restored, both, covered, uncovered = map(sample, ("hidden", "restored", "both", "covered", "uncovered"))
    assert [s["webview_buffers"] for s in (paused, restored, both, covered, uncovered)] == [0, 2, 4, 2, 4]
    assert paused["webview_buffer_bytes"] == paused["webview_metal_bytes"] == 0
    for previous, current in [(paused, restored), (both, covered)]:
        check_restarted(current, previous)
    for s in (paused, restored, both, covered, uncovered):
        assert s["gpu_failures"] == 0
        assert 0 <= s["webview_metal_bytes"] <= s["webview_buffer_bytes"]
        assert s["drawable_trims"] == paused["drawable_trims"]
    print("已驗證客體顯示桌面，以及日曆與天氣互相遮蔽時的快照回收與恢復。")
    return paused, restored


def web_idle(executable, root, process, resolution):
    """兩個並排的本機頁面閒置後，查核命令列和 MCP 的實際配置量。"""
    request(process, 1, "initialize", {"protocolVersion": "2025-06-18"})
    process.stdin.write('{"jsonrpc":"2.0","method":"notifications/initialized"}\n')
    assert "framebuffer" not in read(process, 2)
    env = dict(os.environ, AGENTICOS_NATIVE_SMOKE_ROOT=str(root), AGENTICOS_NATIVE_SMOKE_PHASE="web-idle-a")
    samples = []
    with (root / "test.log").open("w") as log:
        app = subprocess.Popen([executable, "-appResolution", resolution], env=env, stdout=log, stderr=log)
        try:
            deadline = time.monotonic() + 60
            while not (root / "web-idle.json").exists():
                assert app.poll() is None and time.monotonic() < deadline, "未收到兩個靜止視窗的統計"
                if (root / "web-shared.json").exists():
                    cli = status(executable)
                    mcp = read(process, 3 + len(samples))
                    samples.append((cli["framebuffer"], mcp["framebuffer"]))
                time.sleep(.2)
            app.wait(timeout=40)
        finally:
            if app.poll() is None:
                app.terminate()
                app.wait(timeout=10)
    report = json.loads((root / "web-idle-a.json").read_text())
    assert app.returncode == 0 and report["success"], report
    assert "framebuffer" not in read(process, 3 + len(samples))
    raw, idle, hidden, restored = [
        json.loads((root / f"web-{name}.json").read_text())
        for name in ("active", "idle", "hidden", "restored")
    ]
    assert [s["webview_buffers"] for s in (raw, idle, hidden, restored)] == [4, 3, 0, 3]
    assert hidden["webview_buffer_bytes"] == hidden["webview_metal_bytes"] == 0
    assert idle["webview_buffer_bytes"] < raw["webview_buffer_bytes"]
    keys = ("webview_buffers", "webview_buffer_bytes", "webview_metal_bytes", "webview_gpu_failures",
            "webview_packed_count", "webview_original_bytes", "webview_packed_bytes", "webview_reused_bytes")
    chat = json.loads((root / "display-chat.json").read_text())["framebuffer"]
    for snapshot in (raw, idle, hidden, restored, chat):
        check_packed(snapshot)
    assert idle["webview_packed_count"] == 2 and idle["webview_reused_bytes"] > 0
    assert all(idle[k] == restored[k] == chat[k] for k in keys) and idle["webview_gpu_failures"] == 0
    assert any(all(cli[k] == mcp[k] == idle[k] for k in keys) for cli, mcp in samples), samples
    print("日曆與規格遷移測試的快照配置，App、內建對話、CLI、MCP 及恢復後一致", idle["webview_buffer_bytes"], "位元組")
    print("靜止原圖、縮減後資料、重用原色位元組", idle["webview_original_bytes"],
          idle["webview_packed_bytes"], idle["webview_reused_bytes"])


def guest_only(executable, root, resolution):
    env = dict(os.environ, AGENTICOS_NATIVE_SMOKE_ROOT=str(root), AGENTICOS_NATIVE_SMOKE_PHASE="web-visibility-a")
    with (root / "test.log").open("w") as log:
        subprocess.run([executable, "-appResolution", resolution], env=env, stdout=log,
                       stderr=log, check=True, timeout=90)
    report = json.loads((root / "web-visibility-a.json").read_text())
    assert report["success"], report
    guest_windows(root)


def panel_writes(executable, root, process, resolution, *, require_batch=False):
    """驗證分區或遮蔽更新，並在同一個顯示工作階段核對公開介面。"""
    phase = "web-rectangles-a" if require_batch else "web-visibility-a"
    ready = root / ("web-columns.json" if require_batch else "display-active.json")
    request(process, 1, "initialize", {"protocolVersion": "2025-06-18"})
    process.stdin.write('{"jsonrpc":"2.0","method":"notifications/initialized"}\n')
    assert "framebuffer" not in read(process, 2)
    env = dict(os.environ, AGENTICOS_NATIVE_SMOKE_ROOT=str(root),
               AGENTICOS_NATIVE_SMOKE_PHASE=phase, AGENTICOS_CHECK_PANEL_WRITES="1")
    with (root / "test.log").open("w") as log:
        app = subprocess.Popen([executable, "-appResolution", resolution], env=env, stdout=log, stderr=log)
        try:
            deadline = time.monotonic() + 40
            while not ready.exists():
                assert app.poll() is None and time.monotonic() < deadline, "未收到客體畫格"
                time.sleep(.1)
            cli = status(executable)
            mcp = read(process, 3)
            (root / "cli.json").write_text(json.dumps(cli))
            (root / "mcp.json").write_text(json.dumps(mcp))
            (root / "queried").touch()
            app.wait(timeout=70)
        finally:
            if app.poll() is None:
                app.terminate()
                app.wait(timeout=10)
    result = json.loads((root / (phase + ".json")).read_text())
    assert app.returncode == 0 and result["success"], result
    assert (root / "display-monitor.png").stat().st_size > 1000
    assert "framebuffer" not in read(process, 4)
    direct = env.get("AGENTICOS_CPU_FRAME_SYNC") != "1" and env.get("AGENTICOS_METAL_PANEL_COMPOSE") != "0"
    if require_batch:
        samples = [(f"日曆 {i}", s) for i, s in enumerate(json.loads(ready.read_text()))]
    else:
        guest_windows(root)
        samples = [("display-active", json.loads(ready.read_text()))]
    for name in ("cli", "mcp", "display-chat"):
        samples.append((name, json.loads((root / (name + ".json")).read_text())))
    if not require_batch:
        samples.append(("guest-uncovered", json.loads((root / "guest-uncovered.json").read_text())))
    enabled = direct and env.get("AGENTICOS_METAL_PANEL_BATCH") != "0" and env.get("AGENTICOS_METAL_SINGLE_TILE") != "1"
    last_count = last_bytes = last_batches = last_batch_bytes = 0
    for name, obj in samples:
        sample = obj.get("framebuffer", obj)
        count, size = sample["direct_panel_regions"], sample["direct_panel_bytes"]
        batches, batch_bytes = sample["direct_panel_batches"], sample["direct_panel_batch_bytes"]
        assert count >= 2*batches >= 2*last_batches and size >= batch_bytes >= last_batch_bytes
        assert batch_bytes % 4 == 0 and 8*batches <= batch_bytes <= 4*sample["width"]*sample["height"]*batches
        if not enabled:
            assert not batches and not batch_bytes
        elif require_batch and name in ("cli", "mcp", "display-chat"):
            assert batches > 0 and batch_bytes > 0
        last_batches, last_batch_bytes = batches, batch_bytes
        assert sample["published"] > 0 and sample["gpu_failures"] == 0
        assert count >= last_count and size >= last_bytes and (size > 0) == direct
        assert size % 4 == 0 and 4 * count <= size <= 4 * count * sample["width"] * sample["height"]
        last_count, last_bytes = count, size
        print(name, "直寫區域", count, "位元組", size, "批次", batches, "批次位元組", batch_bytes)


def test(executable, root, process, guest_visibility, resolution="1080p"):
    request(process, 1, "initialize", {"protocolVersion": "2025-06-18"})
    process.stdin.write('{"jsonrpc":"2.0","method":"notifications/initialized"}\n')
    assert "framebuffer" not in read(process, 2) and "framebuffer" not in status(executable)
    env = dict(os.environ, AGENTICOS_NATIVE_SMOKE_ROOT=str(root), AGENTICOS_NATIVE_SMOKE_PHASE="display-monitor-a",
               AGENTICOS_CHECK_GUEST_VISIBILITY="1" if guest_visibility else "0")
    with (root / "test.log").open("w") as log:
        app = subprocess.Popen([executable, "-appResolution", resolution], env=env, stdout=log, stderr=log)
        try:
            def wait_for(name):
                deadline = time.monotonic() + 35
                while not (root / name).exists():
                    assert app.poll() is None and time.monotonic() < deadline, f"等候 {name} 失敗"
                    time.sleep(0.1)
                return json.loads((root / name).read_text())

            start = wait_for("display-active.json")
            height = int(resolution[:-1])
            assert (start["width"], start["height"]) == (height * 16 // 9, height)
            assert 0 < start["gpu_samples_1s"] <= 256
            assert 0 < start["gpu_p95_us"] <= start["gpu_max_us"]
            print("近一秒 GPU 指令", start["gpu_samples_1s"], "筆，P95", start["gpu_p95_us"], "μs，最大", start["gpu_max_us"], "μs")
            if height == 720:
                assert start["webview_metal_frames"] == start["webview_gpu_samples_1s"] == 0
                assert start["webview_gpu_p95_us"] == start["webview_gpu_max_us"] == 0
            else:
                assert 0 < start["webview_gpu_samples_1s"] <= 256
                assert 0 < start["webview_gpu_p95_us"] <= start["webview_gpu_max_us"]
            print("近一秒 WebView GPU 比對", start["webview_gpu_samples_1s"], "筆，P95",
                  start["webview_gpu_p95_us"], "μs，最大", start["webview_gpu_max_us"], "μs")
            cli = status(executable)
            mcp = read(process, 3)
            (root / "cli.json").write_text(json.dumps(cli))
            (root / "mcp.json").write_text(json.dumps(mcp))
            check(cli["framebuffer"], start)
            check(mcp["framebuffer"], cli["framebuffer"])
            print("顯示緩衝區上限", start["framebuffer_slots"], "個，完整容量", start["framebuffer_bytes"],
                  "位元組。快照 GPU / CPU", start["metal_snapshots"], "/", start["cpu_snapshots"])
            invalid = request(process, 4, "tools/call", {"name": "apple_display_settings", "arguments": {"x": 1}})
            assert invalid["isError"] and "framebuffer" not in invalid["structuredContent"]
            # 保持視窗可見。開機動畫與最後一次重疊可能跨過第一次計時檢查。
            deadline = time.monotonic() + 7
            time.sleep(3.6)
            while True:
                idle = status(executable)["framebuffer"]
                check(idle, mcp["framebuffer"])
                assert idle["drawable_trims"] == start["drawable_trims"]
                if 2 * idle["framebuffer_active_bytes"] == idle["framebuffer_bytes"]:
                    break
                assert time.monotonic() < deadline, "可見桌面閒置後未釋放備用畫格"
                time.sleep(0.25)
            (root / "visible-idle.json").write_text(json.dumps(idle))
            (root / "queried").touch()
            hidden = wait_for("display-hidden.json")
            check(hidden, idle, hidden=True, trimmed=True)
            assert hidden["drawable_trims"] == start["drawable_trims"] + 1
            assert hidden["framebuffer_trims"] == hidden["framebuffer_expansions"]
            assert hidden["framebuffer_active_bytes"] == hidden["framebuffer_bytes"] // 2
            print("省下的畫格容量", hidden["framebuffer_bytes"] - hidden["framebuffer_active_bytes"], "位元組")
            hidden_cli = status(executable)["framebuffer"]
            hidden_mcp = read(process, 5)["framebuffer"]
            (root / "hidden_cli.json").write_text(json.dumps(hidden_cli))
            check(hidden_cli, hidden, hidden=True, trimmed=True)
            check(hidden_mcp, hidden_cli, hidden=True, trimmed=True)
            for key in ("framebuffer_trims","framebuffer_active_bytes","framebuffer_expansions"):
                assert hidden_mcp[key] == hidden_cli[key] == hidden[key]
            assert hidden_mcp["webview_metal_frames"] == hidden["webview_metal_frames"]
            (root / "queried-hidden").touch()
            app.wait(timeout=30)
            result = json.loads((root / "display-monitor-a.json").read_text())
            assert app.returncode == 0 and result["success"], result
            chat = json.loads((root / "display-chat.json").read_text())
            check(chat["framebuffer"], hidden_mcp)
            for key in ("drawable_width", "drawable_height"):
                assert chat["framebuffer"][key] == start[key]
            assert chat["framebuffer"]["drawable_trims"] == hidden["drawable_trims"]
            assert chat["framebuffer"]["presented"] > hidden_mcp["presented"]
            print("Metal 輸出", start["drawable_width"], "×", start["drawable_height"],
                  "短暫隱藏維持尺寸，持續隱藏縮至 1 × 1 後已恢復上屏。")
            check_restarted(chat["framebuffer"], hidden_mcp)
            if height > 720:
                assert chat["framebuffer"]["webview_gpu_samples_1s"] > 0
            print("WebView 快照比對", "Metal" if start["webview_metal_frames"] else "CPU")
            if guest_visibility:
                paused, restored = guest_windows(root)
                check(paused, chat["framebuffer"], hidden=True)
                check(restored, paused)
                assert restored["drawable_trims"] == chat["framebuffer"]["drawable_trims"]
            assert (root / "display-monitor.png").stat().st_size > 1000
        finally:
            if app.poll() is None:
                app.terminate()
                app.wait(timeout=10)
    assert "framebuffer" not in read(process, 6) and "framebuffer" not in status(executable)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", required=True, type=Path)
    parser.add_argument("--keep-environment", action="store_true", help="測試成功後仍保留完整的 Linux 測試環境")
    parser.add_argument("--resolution", choices=["720p", "1080p", "1440p", "2160p"], default="1080p",
                        help="Mac App 桌面解析度，預設 1080p")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--web-idle", action="store_true", help="核對靜止頁面的基準、隱藏回收、恢復、CLI 及 MCP")
    mode.add_argument("--guest-only", action="store_true", help="只驗證客體視窗通知與回收，主機視窗可被遮蔽")
    mode.add_argument("--panel-writes", action="store_true", help="驗證面板直寫統計、浮窗、CLI 及 MCP，主機視窗可被遮蔽")
    mode.add_argument("--panel-batches", action="store_true", help="透過日曆分區更新驗證批次直寫、CLI 與 MCP")
    mode.add_argument("--guest-visibility", action="store_true", help="驗證支援視窗可見通知的 Linux 桌面")
    args = parser.parse_args()
    contents = args.app.resolve() / "Contents"
    bundle = plistlib.loads((contents / "Info.plist").read_bytes())
    if bundle["CFBundleIdentifier"] != "dev.agenticos.apple.local-desktop-smoke":
        parser.error("請使用隔離的 local-desktop-smoke Debug 組建")
    with smoke_workspace(keep_environment=args.keep_environment) as root:
        run_display(contents / "MacOS/AgenticOS", root, args)


def run_display(executable, root, args):
    if args.guest_only:
        guest_only(executable, root, args.resolution)
        return
    with subprocess.Popen([executable, "--display-mcp"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          text=True) as process:
        try:
            if args.web_idle:
                web_idle(executable, root, process, args.resolution)
                return
            if args.panel_batches or args.panel_writes:
                panel_writes(executable, root, process, args.resolution, require_batch=args.panel_batches)
                return
            else:
                test(executable, root, process, args.guest_visibility, args.resolution)
        finally:
            process.stdin.close()
            process.wait(timeout=5)
    print("已驗證浮窗、日曆最大化、隱藏期間縮放、快照釋放與恢復、CLI、MCP、內建對話與桌面結束後清除資料。")


if __name__ == "__main__":
    main()
