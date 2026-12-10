"""準備 Strata 需要的模型資料，並產生已選模型及裝置的引擎設定。"""
import json
import os
from pathlib import Path
import subprocess
import sys

base = Path(__file__).resolve().parent
control = base / "control"
model_id, backend = (base / "profile").read_text().split()


def prepare(model):
    tools = control / "tools"

    def python_tool(name, *args):
        subprocess.run([base / "python", tools / name, *args], check=True)

    if model_id == "inkling-2-mini":
        export = base / "tokenizer-export"
        subprocess.run([base / "run", "--export-tokenizer", model, export], check=True)
        python_tool("inkling_tokenizer.py", "--hf-json", export / "tokenizer.hf.json",
                    "--template", export / "chat_template.jinja", "--out", base / "tokenizer")
        return
    python_tool("qwen4_split_gguf.py", "--gguf", model, "--out", base / "trunk.gguf")
    python_tool("qwen4_mtp_rt.py", "--gguf", model, "--out", base / "mtp", "--experts", "native")
    # iq_pack 使用 sys.executable 啟動 tokenizer，子程序也必須走隔離的 glibc。
    import runpy
    sys.executable = str(base / "python")
    sys.path[:0] = [str(tools), str(control)]
    script = tools / "iq_pack.py"
    sys.argv = [str(script), "--gguf", str(base / "trunk.gguf"),
                "--out", str(base / "pack"), "--compat-bf16"]
    try:
        runpy.run_path(str(script), run_name="__main__")
    except SystemExit as exc:
        if exc.code:
            raise
    from strata_control.qwen4_family import write_uniform_profile
    write_uniform_profile(base / "profile.bin")


def configure(model, alias, device):
    inkling = model_id == "inkling-2-mini"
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
    if inkling:
        profile_file = Path("/etc/agenticos-local-ai/strata-profiles") / f"{model_id}-{backend}.json"
        settings = json.loads(profile_file.read_text()) if profile_file.is_file() else {}
        allowed = {"chunk", "vram_reserve_mib"}
        if backend == "cuda":
            allowed.update({"vram_experts_gb", "kv_offload"})
        if not isinstance(settings, dict) or settings.keys() - allowed:
            sys.exit(f"Strata 站台設定含有無法套用的參數：{profile_file}")
        for key in ("chunk", "vram_reserve_mib"):
            if key in settings and (type(settings[key]) is not int or settings[key] <= 0):
                sys.exit(f"Strata 的 {key} 必須為正整數")
        if "vram_experts_gb" in settings and (type(settings["vram_experts_gb"]) not in (int, float)
                or not 0 <= settings["vram_experts_gb"] < float("inf")):
            sys.exit("Strata 的 vram_experts_gb 必須為有限且非負的數值")
        if settings.get("kv_offload", "on") not in ("auto", "on", "off"):
            sys.exit("Strata 的 kv_offload 設定有誤")
        args = ["--native", model, "--max-context", str(context), "--parallel", "1",
                "--gpu", gpu, "--draft", "off", "--vram-reserve-mib", str(settings.get("vram_reserve_mib", 1024))]
        if "chunk" in settings:
            args += ["--chunk", str(settings["chunk"])]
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
        trunk = str(base / "trunk.gguf")
        args = ["--pack", str(base / "pack"), "--native", trunk, "--native-dense-gguf", trunk,
                "--ple-gguf", str(ple), "--expert-profile", str(base / "profile.bin"),
                "--expert-cache", "auto", "--kv", "int8", "--max-context", str(context),
                "--prefill", "4096" if backend == "hip" else "1024", "--vram-reserve-mib", "1024"]
        config.update(model_name=alias+"-UD-Q4_K_M", aliases=[alias], arch="qwen4exp_q4_lite",
                      tokenizer=str(base / "pack/tokenizer"), qwen4_mtp=str(base / "mtp"),
                      qwen4_mtp_mode="on", qwen4_mtp_spec=2)
    config["args"] = args
    Path("server.json").write_text(json.dumps(config), encoding="utf-8")


if __name__ == "__main__":
    if sys.argv[1] == "prepare":
        prepare(sys.argv[2])
    elif sys.argv[1] == "configure":
        configure(*sys.argv[2:])
    else:
        sys.exit(2)
