"""準備 Strata 需要的模型資料，並產生已選模型及裝置的引擎設定。"""
import json
import os
from pathlib import Path
import subprocess
import sys

base = Path(__file__).resolve().parent
control = base / "control"
polystrata = base / "polystrata"
model_id, backend = (base / "profile").read_text().split()


def prepare(model, target=base):
    tools = control / "tools"

    def python_tool(name, *args):
        subprocess.run([base / "python", tools / name, *args], check=True)

    if polystrata.is_dir():
        subprocess.run([base / "python", polystrata / "tools/strata_tokenizer.py", "--gguf", model,
                        "--out", base, "--check"], check=True)
        return
    if model_id == "inkling-2-mini":
        export = base / "tokenizer-export"
        subprocess.run([base / "run", "--export-tokenizer", model, export], check=True)
        python_tool("inkling_tokenizer.py", "--hf-json", export / "tokenizer.hf.json",
                    "--template", export / "chat_template.jinja", "--out", base / "tokenizer")
        return
    python_tool("qwen4_split_gguf.py", "--gguf", model, "--out", target / "trunk.gguf")
    python_tool("qwen4_mtp_rt.py", "--gguf", model, "--out", target / "mtp", "--experts", "native")
    # iq_pack 使用 sys.executable 啟動 tokenizer，子程序也必須走隔離的 glibc。
    import runpy
    sys.executable = str(base / "python")
    sys.path[:0] = [str(tools), str(control)]
    script = tools / "iq_pack.py"
    sys.argv = [str(script), "--gguf", str(target / "trunk.gguf"),
                "--out", str(target / "pack"), "--compat-bf16"]
    try:
        runpy.run_path(str(script), run_name="__main__")
    except SystemExit as exc:
        if exc.code:
            raise
    from strata_control.qwen4_family import write_uniform_profile
    write_uniform_profile(target / "profile.bin")


def station_settings(allowed, context=None):
    suffix = "" if context is None else f"-{context}"
    path = Path("/etc/agenticos-local-ai/strata-profiles") / f"{model_id}-{backend}{suffix}.json"
    values = json.loads(path.read_text()) if path.is_file() else {}
    if not isinstance(values, dict) or values.keys() - allowed:
        sys.exit(f"Strata 站台設定含有無法套用的參數：{path}")
    return values


def inkling_settings(context):
    allowed = {"chunk", "vram_reserve_mib"}
    if polystrata.is_dir() or backend == "hip":
        allowed.add("kv")
    elif backend == "cuda":
        allowed.update({"vram_experts_gb", "kv_offload"})
    if polystrata.is_dir():
        allowed.update({"reasoning_budget_tokens", "short_context"})
    values = station_settings(allowed)
    # 短視窗的問答設定不套用到長文件，避免擴大長視窗顯存需求。
    short = values.get("short_context", {})
    if not isinstance(short, dict) or short.keys() - {"kv", "reasoning_budget_tokens"}:
        sys.exit("Inkling 短視窗設定格式有誤")
    if "kv" in short and short["kv"] not in ("fp16", "q8_0", "q4_0"):
        sys.exit("Inkling 短視窗快取精度有誤")
    if type(short.get("reasoning_budget_tokens", 0)) is not int or short.get("reasoning_budget_tokens", 0) < 0:
        sys.exit("Inkling 短視窗思考預算必須為非負整數")
    budget = values.get("reasoning_budget_tokens", 256)
    if type(budget) is not int or budget < 0:
        sys.exit("Inkling 的思考預算必須為非負整數")
    for key in ("chunk", "vram_reserve_mib"):
        if key in values and (type(values[key]) is not int or values[key] <= 0):
            sys.exit(f"Strata 的 {key} 必須為正整數")
    if "vram_experts_gb" in values:
        amount = values["vram_experts_gb"]
        if type(amount) not in (int, float) or not 0 <= amount < float("inf"):
            sys.exit("Strata 的 vram_experts_gb 必須為有限且非負的數值")
    if values.get("kv_offload", "on") not in ("auto", "on", "off"):
        sys.exit("Strata 的 kv_offload 設定有誤")
    formats = ("fp16", "q8_0", "q4_0") if polystrata.is_dir() else ("fp16", "fp8")
    if "kv" in values and values["kv"] not in formats:
        sys.exit("Strata 的 KV 快取格式不適用於目前引擎")
    return {**values, **short} if context == 8192 else values


def selected(name):
    flag = Path("/etc/agenticos-local-ai/strata-community") / name
    if not flag.is_file():
        return None
    digest = flag.read_text().strip()
    if len(digest) != 64 or any(c not in "0123456789abcdef" for c in digest):
        sys.exit("越獄版模型版本格式錯誤")
    directory = Path("/opt/agenticos/local-ai/community") / name / digest
    if (directory / "ready").read_text().strip() != digest:
        sys.exit("越獄版模型尚未通過驗證")
    return directory


def configure(model, alias, device):
    inkling = model_id == "inkling-2-mini"
    alternate = selected("inkling" if inkling else "qwen4")
    target = alternate or base
    if inkling and alternate:
        model = str(target / "model.gguf")
    default_ctx = 65536 if inkling and backend == "cuda" else 8192 if inkling else 16384
    context_file = Path("/etc/agenticos-local-ai/contexts") / model_id
    if context_file.is_file():
        default_ctx = int(context_file.read_text().strip())
    context = int(os.environ.get("AGENTICOS_STRATA_CONTEXT", default_ctx))
    prefix = {"cuda": "CUDA", "hip": "HIP"}[backend]
    gpu = device.removeprefix(prefix)
    if not device.startswith(prefix) or not gpu.isdecimal() or not 1024 <= context <= 1048576:
        sys.exit("Strata 裝置或上下文設定有誤")
    config = {"exe": str(base / "run"), "cwd": str(Path.cwd()), "backend": backend,
              "context": context, "max_context": context, "parallel": 1, "drafting": "off",
              "vision": False}
    settings = inkling_settings(context) if inkling else {}
    if polystrata.is_dir():
        args = ["--model", model, "--max-context", str(context), "--threads", "8",
                "--vram-pool", "--vram-reserve-mib", str(settings.get("vram_reserve_mib", 896)),
                "--kv", settings.get("kv", "q4_0"), "--prompt-batch", str(settings.get("chunk", 256))]
        config.update(exe=str(base / "strata-poly"), model_name=alias, tokenizer=str(base / "tokenizer"),
                      gpu=int(gpu), small_card="off", mtp=False)
        # 預設沿用原本的 256。指定零時省略預算，讓用戶端選擇思考強度。
        budget = settings.get("reasoning_budget_tokens", 256)
        if budget:
            config["reasoning_budget_tokens"] = budget
    elif inkling:
        args = ["--native", model, "--max-context", str(context), "--parallel", "1",
                "--gpu", gpu, "--draft", "off", "--vram-reserve-mib", str(settings.get("vram_reserve_mib", 1024))]
        if "chunk" in settings:
            args += ["--chunk", str(settings["chunk"])]
        if "kv" in settings:
            args += ["--kv", settings["kv"]]
        if backend == "cuda":
            args += ["--kv", "k8v4", "--kv-offload", settings.get("kv_offload", "on"),
                     "--vram-experts-gb", os.environ.get("AGENTICOS_STRATA_VRAM_EXPERTS_GB",
                                                         str(settings.get("vram_experts_gb", 3))),
                     "--ram-experts-gb", os.environ.get("AGENTICOS_STRATA_RAM_EXPERTS_GB", "18"),
                     "--cpu-threads", os.environ.get("AGENTICOS_STRATA_CPU_THREADS", "8")]
        config.update(model_name=alias, arch="inkling2_loop", tokenizer=str(base / "tokenizer"))
    else:
        shard = Path(model)
        ple = shard.with_name(shard.name.replace("00001-of-00002", "00002-of-00002"))
        if ple == shard or not ple.is_file():
            sys.exit("找不到 Qwen4 PLE 分片")
        trunk = str(target / "trunk.gguf")
        tuning = station_settings({"prefill", "kv_resident", "mtp_draft_tokens", "prompt_cache_root"})
        prefill = tuning.get("prefill", 4096 if backend == "hip" else 1024)
        resident = tuning.get("kv_resident")
        # 僅套用符合實測視窗的草稿長度，其他視窗沿用站台設定。
        window = station_settings({"mtp_draft_tokens"}, context)
        draft = window.get("mtp_draft_tokens", tuning.get("mtp_draft_tokens", 2))
        if type(prefill) is not int or prefill < 1:
            sys.exit("Qwen4 預填批次必須為正整數")
        # Strata 0.2.29 的 --spec 使用 kVerifyNarrowT，與 llama.cpp 的草稿上限不同。
        if type(draft) is not int or not 2 <= draft <= 8:
            sys.exit("Strata Qwen4 的 MTP 視窗長度必須為 2 到 8 的整數")
        if "kv_resident" in tuning and (type(resident) is not int or resident < 20480):
            sys.exit("Qwen4 的顯存 KV 串流至少需要 20,480 個位置")
        args = ["--pack", str(target / "pack"), "--native", trunk, "--native-dense-gguf", trunk,
                "--ple-gguf", str(ple), "--expert-profile", str(target / "profile.bin"),
                "--expert-cache", "auto", "--kv", "int8", "--max-context", str(context),
                "--prefill", str(prefill), "--vram-reserve-mib", "1024"]
        # 重用桌面多次請求共用的系統提示，保留引擎原有的前綴一致性檢查。
        root = tuning.get("prompt_cache_root", 512)
        if type(root) is not int or root < 0:
            sys.exit("Qwen4 的系統提示快取門檻必須為非負整數")
        args += ["--prompt-cache-root", str(root)]
        if resident is not None and resident < context:
            args += ["--kv-resident", str(resident)]
        config.update(model_name=alias+"-UD-Q4_K_M", aliases=[alias], arch="qwen4exp_q4_lite",
                      tokenizer=str(base / "pack/tokenizer"), qwen4_mtp=str(target / "mtp"),
                      qwen4_mtp_mode="on", qwen4_mtp_spec=draft)
    config["args"] = args
    images = Path("/opt/agenticos/local-ai/image/current/images.json")
    if images.is_file():
        config["images"] = json.loads(images.read_text())
        family = config["images"].get("model_name") or "qwen-image-2.1-turbo"
        slot = {"z-image-turbo": "z-image", "qwen-image-2.1-turbo": "image"}.get(family)
        image = selected(slot) if slot else None
        if image:
            config["images"]["llm"] = str(image / "model.gguf")
    Path("server.json").write_text(json.dumps(config), encoding="utf-8")


if __name__ == "__main__":
    if sys.argv[1] == "prepare":
        prepare(sys.argv[2])
    elif sys.argv[1] == "prepare-qwen4" and model_id == "qwen4-35b-a3b":
        prepare(sys.argv[2], Path(sys.argv[3]))
    elif sys.argv[1] == "configure":
        configure(*sys.argv[2:])
    else:
        sys.exit(2)
