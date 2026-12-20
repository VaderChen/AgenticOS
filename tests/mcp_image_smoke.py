"""以離線 Linux 容器及固定的生圖引擎替身驗證 MCP 圖片傳輸，不需模型。"""
import base64
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib


def chunk(kind, data):
    return (struct.pack(">I", len(data)) + kind + data
            + struct.pack(">I", zlib.crc32(kind + data)))


def fixture(rgb=b"\x33\x77\xaa", width=512, height=512):
    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    rows = (b"\0" + rgb * width) * height
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header)
            + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def preview_row(rows, y):
    """還原 PNG 的逐列濾波，取得 160 像素寬的 RGB 列。"""
    prev = bytearray(480)
    for j in range(y + 1):
        kind = rows[j * 481]
        row = bytearray(rows[j * 481 + 1:(j + 1) * 481])
        for i in range(len(row)):
            a = row[i - 3] if i >= 3 else 0
            b = prev[i]
            c = prev[i - 3] if i >= 3 else 0
            estimate = a + b - c
            paeth = min((a, b, c), key=lambda v: abs(estimate - v))
            row[i] = (row[i] + (0, a, b, (a + b) // 2, paeth)[kind]) & 255
        prev = row
    return prev


def assert_failure(result, code):
    details = result["structuredContent"]
    assert result["isError"] and set(details) == {"code", "error", "hint"}, result
    assert details["code"] == code and details["error"] and details["hint"], result
    assert result["content"] == [{"type": "text", "text": details["error"] + details["hint"]}], result
    assert "private-source" not in str(result) and "private-prompt" not in str(result)


def check_sources(run, paths, deferred=False, desktop=False):
    calls = [dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
             dict(method="notifications/initialized")]
    for i, path in enumerate(paths, 2):
        request = json.dumps(dict(prompt="private-prompt", source=str(path)))
        params = dict(name="local_image_generate", arguments=dict(request=request))
        if deferred:
            params = dict(name="agenticos.call", arguments=params)
        calls.append(dict(id=i, method="tools/call", params=params))
    data = "".join(json.dumps(dict(jsonrpc="2.0", **m)) + "\n" for m in calls)
    options = ["--desktop-agent"] if desktop else ["--allow", "local_image_generate"]
    if deferred:
        options.append("--defer-tools")
    out = subprocess.check_output(run + ["--mcp", *options], input=data, text=True, timeout=30)
    replies = {r["id"]: r["result"] for r in map(json.loads, out.splitlines())}
    for i, code in enumerate(paths.values(), 2):
        assert_failure(replies[i], code)


def check_source_fd(binary, model):
    """用同一個路徑分辨存取失敗、資料損壞與成功交付。"""
    if os.geteuid() == 0:
        raise SystemExit("請使用有 GPU 權限的一般帳號")
    with tempfile.TemporaryDirectory() as home:
        path = Path(home) / "貼上 原圖.png"
        request = dict(source=str(path), prompt="Blue watercolor", size="512x512",
                       model=model, seed=43)

        def render(source=None):
            env = {"HOME": home}
            descriptors = ()
            if source is not None:
                descriptors = (source.fileno(),)
                env["AGENTICOS_IMAGE_INPUT_FD"] = str(source.fileno())
            return json.loads(subprocess.check_output(
                [binary, "--session-image-worker"], input=json.dumps(request),
                text=True, env=env, pass_fds=descriptors, timeout=120))

        path.write_bytes(fixture())
        with path.open("rb") as original:
            path.chmod(0)
            try:
                with path.open("rb"):
                    raise AssertionError("測試帳號仍可直接讀取原圖")
            except PermissionError:
                pass
            denied = render()
            assert denied.get("code") == "chat_source_access", denied.get("code")
            # 以不完整的資料替換路徑，驗證生圖程序只讀取指定的檔案。
            path.unlink()
            path.write_bytes(fixture()[:24])
            with path.open("rb") as partial:
                invalid = render(partial)
                assert invalid.get("code") == "chat_source_invalid", invalid.get("code")
            result = render(original)
            assert "path" in result, result.get("code", result.get("error"))
            output = Path(result["path"]).resolve(strict=True)
            assert output.is_relative_to(Path(home).resolve())
            with output.open("rb") as image:
                assert image.read(24) == fixture()[:24]
            print("拒絕直接讀取、截斷圖判別與原圖交付通過", result["backend"], "512×512")


if sys.argv[2] == "--source-fd":
    check_source_fd(sys.argv[1], sys.argv[3])
    sys.exit(0)


if sys.argv[2] == "--source-errors":
    # 已配置圖片模型的站台。所有輸入都應在啟動推論前遭拒。
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory:
        missing = Path(directory) / "private-source-missing.png"
        broken = Path(directory) / "private-source-broken.png"
        broken.write_bytes(b"broken")
        paths = {missing: "chat_source_access", broken: "chat_source_invalid"}
        denied = Path(directory) / "private-source-denied.png"
        denied.write_bytes(fixture())
        denied.chmod(0)
        try:
            with denied.open("rb"):
                print("目前帳號可略過檔案權限，跳過拒絕讀取案例")
        except PermissionError:
            paths[denied] = "chat_source_access"
            print("已驗證測試帳號無法開啟完整 PNG")
        for mode in (False, True):
            check_sources([sys.argv[1]], paths, deferred=mode)
        if "--desktop-agent" in sys.argv[3:]:
            check_sources([sys.argv[1]], paths, desktop=True)
            print("桌面 Agent 背景生圖錯誤通過")
        for path, code in paths.items():
            args = json.dumps({"request": json.dumps(dict(prompt="private-prompt", source=str(path)))})
            proc = subprocess.run([sys.argv[1], "--local-tool", "local_image_generate", args],
                                  capture_output=True, text=True, timeout=15)
            assert proc.returncode and code in proc.stderr and "請" in proc.stderr, proc.stderr
            assert "private-" not in proc.stderr and not proc.stdout
    print("CLI、標準及按需 MCP 缺檔、解碼失敗與內容保密通過")
    sys.exit(0)


def check(run, deferred):
    calls = [dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
             dict(method="notifications/initialized")]
    for i, (name, args) in enumerate([
        ("local_image_generate", {"request": '{"prompt":"藍色"}'}),
        ("local_image_generate", {"request": '{"prompt":""}'}),
        ("text_stats", {"text": "hello"}),
        ("cli.local_image_generate", {"request": '{"prompt":"改圖","source":"/fixture.png","seed":0}'}),
        ("local_image_generate", {"request": '{"prompt":"越界","seed":2147483648}'}),
        ("local_image_generate", {"request": '{"prompt":"橫式","size":"768x432"}'}),
        ("local_image_generate", {"request": '{"prompt":"直式","size":"432x768","source":"/fixture.png","seed":0}'}),
        ("local_image_generate", {"request": '{"prompt":"越界","size":"4096x4096"}'}),
        ("local_image_generate", {"request": '{"prompt":"自動","size":"auto","source":"/wide.png","seed":0}'}),
        ("local_image_generate", {"request": '{"prompt":"未選原圖","size":"auto"}'}),
        ("local_image_generate", {"request": '{"prompt":"保留","source":"/red.png","seed":0,"keep_face":true,"keep_pose":true,"face_box":[2500,2500,7500,7500]}'}),
        ("local_image_generate", {"request": '{"prompt":"無原圖","keep_pose":true}'}),
        ("local_image_generate", {"request": '{"prompt":"越界","source":"/red.png","keep_face":true,"face_box":[0,0,10001,10000]}'}),
        ("local_image_generate", {"request": '{"prompt":"無臉","source":"/red.png","seed":0,"keep_face":true}'}),
    ], 2):
        params = dict(name=name, arguments=args)
        if deferred:
            params = dict(name="agenticos.call", arguments=params)
        calls.append(dict(id=i, method="tools/call", params=params))
    data = "".join(json.dumps(dict(jsonrpc="2.0", **m)) + "\n" for m in calls)
    cmd = run + ["--mcp", "--allow", "local_image_generate,text_stats"]
    if deferred:
        cmd.append("--defer-tools")
    out = subprocess.check_output(cmd, input=data, text=True, timeout=60)
    replies = {r["id"]: r["result"] for r in map(json.loads, out.splitlines())}
    for i in (2, 5, 7, 8, 10, 12, 15):
        result = replies[i]
        assert not result["isError"], result["content"][0]
        text, image = result["content"]
        meta = result["structuredContent"]
        fields = {"path", "model", "backend", "seed", "width", "height"}
        if i in (12, 15):
            fields.add("face_masks")
            assert meta["face_masks"] == (1 if i == 12 else 0)
        assert json.loads(text["text"]) == meta and set(meta) == fields
        assert (meta["width"], meta["height"]) == {7: (768, 432), 8: (432, 768), 10: (768, 432)}.get(i, (512, 512))
        assert type(meta["seed"]) is int and 0 <= meta["seed"] <= 2147483647
        if i == 5:
            assert meta["seed"] == 0
        assert meta["path"].endswith(".png") and meta["model"] == "fixture"
        assert image["type"] == "image" and image["mimeType"] == "image/png"
        png = base64.b64decode(image["data"], validate=True)
        assert png.startswith(b"\x89PNG\r\n\x1a\n") and png.endswith(chunk(b"IEND", b""))
        assert struct.unpack(">II", png[16:24]) == (160, 160)
        pos, compressed = 8, bytearray()
        while pos < len(png):
            size, kind = struct.unpack(">I4s", png[pos:pos+8])
            payload = png[pos+8:pos+8+size]
            assert png[pos:pos+12+size] == chunk(kind, payload)
            if kind == b"IDAT":
                compressed.extend(payload)
            pos += 12 + size
        rows = zlib.decompress(compressed)
        assert len(rows) == 160 * 481 and rows[1:4] == (bytes([32, 36, 44]) if i in (7, 8, 10) else b"\x33\x77\xaa")
        if i == 12:
            # 原圖為紅色，模擬引擎輸出全藍。檢查中心、框外過渡及遠處。
            row = preview_row(rows, 80)

            def pixel(x):
                return row[x*3:x*3+3]

            assert pixel(80) == b"\xff\x00\x00" and pixel(10) == b"\x33\x77\xaa"
            assert 51 < pixel(37)[0] < 255 and 0 < pixel(37)[2] < 170
    assert replies[13]["isError"] and replies[14]["isError"]
    assert replies[3]["isError"] and not replies[4]["isError"]
    assert replies[6]["isError"] and replies[9]["isError"] and replies[11]["isError"]
    for i in (3, 4, 6):
        assert [part["type"] for part in replies[i]["content"]] == ["text"]
    assert replies[2]["structuredContent"]["path"] != replies[5]["structuredContent"]["path"]


with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory:
    root = Path(directory)
    (root / "fixture.png").write_bytes(fixture())
    (root / "red.png").write_bytes(fixture(b"\xff\x00\x00"))
    (root / "wide.png").write_bytes(fixture(width=768, height=432))
    (root / "passwd").write_text("agenticos:x:1000:1000:Test:/tmp:/bin/sh\n")
    (root / "images.json").write_text(json.dumps(dict(
        exe="/engine", diffusion_model="d", vae="v", llm="l", args=[], model_name="fixture")))
    engine = root / "engine"
    engine.write_text("""#!/bin/sh
set -eu
while [ "$#" -gt 0 ]; do
    case "$1" in
        --diffusion-model) model=$2 ;;
        --llm|--t5xxl) encoder=$1 ;;
        --sigmas) custom=1 ;;
        -o) output=$2 ;;
        -s) seed=$2 ;;
        -W) width=$2 ;;
        -H) height=$2 ;;
        --prompt-file) prompt=$2 ;;
        --strength) strength=$2 ;;
        --init-img) input=$2; test -s "$2"; test "$seed" = 0 ;;
    esac
    shift
done
if grep -q '^保留' "$prompt"; then
    grep -q 'facial features' "$prompt"
    grep -q 'original pose' "$prompt"
    test "$strength" = 0.32
fi
case "$model" in
    chroma) test "$encoder" = --t5xxl && test -z "${custom:-}" || exit 1 ;;
    ernie) test "$encoder" = --llm && test -z "${custom:-}" || exit 1 ;;
esac
case "$width:$height" in
    768:432) /bin/cp /wide.png "$output" ;;
    432:768) /bin/cp "$input" "$output" ;;
    512:512) /bin/cp /fixture.png "$output" ;;
    *) exit 1 ;;
esac
""")
    engine.chmod(0o755)
    command = ["docker", "run", "--rm", "-i", "--network", "none", "--pull", "never",
               "--platform", sys.argv[2], "-v", f"{Path(sys.argv[1]).resolve(strict=True)}:/agenticos:ro",
               "-v", f"{root}/passwd:/etc/passwd:ro", "-v", f"{engine}:/engine:ro",
               "-v", f"{root}/red.png:/red.png:ro",
               "-v", f"{root}/fixture.png:/fixture.png:ro", "-v", f"{root}/wide.png:/wide.png:ro",
               "-v", f"{root}/images.json:/opt/agenticos/local-ai/image/current/images.json:ro",
               "alpine:3.24.4", "/agenticos"]
    # 使用兩個獨立的安裝目錄，檢查模型識別、文字編碼器與取樣排程。
    profiles = {"chroma": "uncanny-chroma-v1.3-flash", "ernie": "ernie-image-turbo-unfiltered-q8"}
    calls = [dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
             dict(method="notifications/initialized")]
    named = command[:-2]
    for i, (slot, model) in enumerate(profiles.items(), 2):
        profile = root / (slot + ".json")
        profile.write_text(json.dumps(dict(exe="/engine", diffusion_model=slot, llm="encoder",
                                           vae="vae", model_name=model, args=[])))
        named.extend(["-v", f"{profile}:/opt/agenticos/local-ai/image/{slot}/images.json:ro"])
        params = dict(name="local_image_generate", arguments={"request": json.dumps(dict(prompt="茶壺", model=model))})
        calls.append(dict(id=i, method="tools/call", params=params))
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **c)) + "\n" for c in calls)
    out = subprocess.check_output(named + command[-2:] + ["--mcp", "--allow", "local_image_generate"],
                                  input=wire, text=True, timeout=60)
    results = {r["id"]: r["result"] for r in map(json.loads, out.splitlines())}
    for i, model in enumerate(profiles.values(), 2):
        assert not results[i]["isError"], results[i]["content"][0]
        assert results[i]["structuredContent"]["model"] == model
    print("兩個文生圖模型的 MCP 參數與編碼器通過")
    for mode in (False, True):
        check(command, mode)
        check_sources(command, {"/private-source.png": "chat_source_access",
                                "/engine": "chat_source_invalid"}, deferred=mode)
    print(sys.argv[2], "一般與按需 MCP 圖片、錯誤隔離及文字工具通過")

    request = json.dumps({"request": json.dumps({"prompt": "茶壺", "seed": 42})})
    metadata = json.loads(subprocess.check_output(
        command + ["--local-tool", "local_image_generate", request], timeout=60))
    assert metadata["seed"] == 42 and "preview" not in metadata
    if len(sys.argv) > 3:
        # 可額外傳入同架構的 lib 測試檔，離線走完三輪對話與重開流程。
        unit = Path(sys.argv[3]).resolve(strict=True)
        (root / "edit.png").write_bytes(fixture(bytes([88, 44, 22])))
        engine.write_text("""#!/bin/sh
set -eu
input=
while [ "$#" -gt 0 ]; do
    case "$1" in
        -o) output=$2 ;;
        -s) seed=$2 ;;
        --prompt-file) prompt=$2 ;;
        --strength) strength=$2 ;;
        --init-img) input=$2 ;;
    esac
    shift
done
if [ -n "$input" ]; then
    test -s "$input"
    /bin/cp /edit.png "$output"
else
    test "$seed" = 12345
    /bin/cp /fixture.png "$output"
fi
""")
        subprocess.run(command[:-2] + [
            "--user", "1000:1000", "-w", "/tmp", "-e", "HOME=/tmp",
            "-e", "AOS_TEST_IMAGE_BINARY=/agenticos", "-v", f"{unit}:/unit:ro",
            "-v", f"{root}/edit.png:/edit.png:ro", command[-2], "/unit", "--exact",
            "session::tests::session_image_roundtrip", "--ignored", "--nocapture",
        ], check=True, timeout=90)

    # 裝置、顯存及引擎由容器內替身提供，走實際 MCP、降權、轉圖與重試流程。
    engine.write_text("""#!/bin/sh
set -eu
if [ "$1" = --list-devices ]; then
    printf 'CPU\tHost\nCUDA0\tGPU\nVulkan0\tGPU\n'
    exit
fi
stream=no
edit=no
while [ "$#" -gt 0 ]; do
    case "$1" in
        -o) output=$2 ;;
        -s) seed=$2 ;;
        --backend) device=$2 ;;
        --offload-to-cpu) stream=yes ;;
        --prompt-file) scenario=$(/bin/cat "$2") ;;
        --prompt-file) prompt=$2 ;;
        --strength) strength=$2 ;;
        --init-img) test -s "$2"; edit=yes ;;
    esac
    shift
done
test "$seed" = 2147483647
test "$edit" = yes
test ! -e "$output"
case "$scenario:$device:$stream" in
    spill:cuda0:yes|low:cpu:no|direct:cuda0:no) ;;
    retry:cuda0:no|retry:vulkan0:no|invalid:cuda0:no)
        echo partial > "$output"
        if [ "$scenario" = invalid ]; then echo "bad model" >&2
        elif [ "$device" = cuda0 ]; then echo "cudaMalloc failed: out of memory" >&2
        else echo "VK_ERROR_OUT_OF_DEVICE_MEMORY"; fi
        exit 1 ;;
    retry:cuda0:yes|retry:cpu:no|invalid:cuda0:yes)
        test -s "${output%/*}/output.png" ;;
    *) exit 2 ;;
esac
/bin/cp /fixture.png "$output"
""")
    smi = root / "smi"
    cmd = command[:-2] + ["-v", f"{smi}:/usr/bin/nvidia-smi:ro"] + command[-2:]
    for device, free, limit, scenarios in [
        ("cuda0", 8192, None, {"direct": "cuda0", "retry": "cuda0", "invalid": None}),
        ("cuda0", 2048, None, {"spill": "cuda0"}),
        ("cuda0", 512, None, {"low": "cpu"}),
        ("vulkan0", 8192, None, {"retry": "cpu"}),
        ("cuda0", 512, "512m", {"direct": "cuda0", "retry": None}),
        ("cuda0", "512\n10240", None, {"direct": "cuda0"}),
    ]:
        rows = "\n".join(f"{idx}, GPU-{idx:08x}, {mib}" for idx, mib in enumerate(str(free).splitlines()))
        smi.write_text(f"#!/bin/sh\nprintf '%s\\n' '{rows}'\n")
        smi.chmod(0o755)
        options = ["--backend", device, "--diffusion-fa"]
        if device == "cuda0":
            options += ["--mmap", "--rng", "cuda", "--sampler-rng", "cuda"]
        (root / "images.json").write_text(json.dumps(dict(
            exe="/engine", diffusion_model="/fixture.png", vae="/fixture.png", llm="/fixture.png",
            args=options, model_name="fixture")))
        messages = [dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
                    dict(method="notifications/initialized")]
        for rid, scenario in enumerate(scenarios, 2):
            request = json.dumps(dict(prompt=scenario, source="/fixture.png", seed=2147483647))
            messages.append(dict(id=rid, method="tools/call", params=dict(
                name="local_image_generate", arguments=dict(request=request))))
        payload = "".join(json.dumps(dict(jsonrpc="2.0", **m)) + "\n" for m in messages)
        run = cmd if not limit else cmd[:2] + ["--memory", limit] + cmd[2:]
        out = subprocess.check_output(run + ["--mcp", "--allow", "local_image_generate"],
                                      input=payload, text=True, timeout=60)
        replies = {r["id"]: r["result"] for r in map(json.loads, out.splitlines())}
        for rid, (scenario, expected) in enumerate(scenarios.items(), 2):
            result = replies[rid]
            assert result["isError"] == (expected is None), (scenario, result["content"][0])
            if limit and scenario == "retry":
                assert_failure(result, "out_of_memory")
            if scenario == "invalid":
                assert "structuredContent" not in result
            if expected:
                assert result["structuredContent"]["seed"] == 2147483647
                assert result["structuredContent"]["backend"] == expected
                assert result["content"][1]["type"] == "image"
    print(sys.argv[2], "CUDA 顯存調度、多卡、記憶體上限、Vulkan 回退、改圖與一般錯誤隔離通過")
