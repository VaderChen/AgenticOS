"""在暫存站台用小型權重與實際校驗流程測試模型安裝、切換及失敗保留。"""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile

src = Path(__file__).resolve().parents[1] / "linux/installer"


def executable(path, body):
    path.write_text("#!/bin/sh\nset -eu\n" + body + "\n")
    path.chmod(0o755)


with tempfile.TemporaryDirectory() as temp:
    root = Path(temp)
    tools = root / "tools"
    base = root / "base"
    cache = root / "cache"
    for directory in [tools, base / "cuda", base / "nvidia/lib", cache]:
        directory.mkdir(parents=True)
    executable(base / "cuda/loader", "exit 1")
    (base / "nvidia/lib/libcuda.so.1").touch()
    for tool, name in [("local-ai-install-image", "install-image"),
                       ("local-ai-strata-community", "agenticos-strata-community")]:
        s = (src / tool).read_text()
        for path, dest in [("/opt/agenticos/local-ai", base), ("/usr/local/libexec", tools),
                           ("/usr/local/sbin", tools), ("/var/lib/agenticos-local-ai", root / "data"),
                           ("/etc/agenticos-local-ai", root / "etc"), ("/dev/nvidia-uvm", "/dev/null"),
                           ("/etc/group", "/dev/null")]:
            s = s.replace(path, str(dest))
        executable(tools / name, s)
    for cmd in ["apk", "addgroup", "curl", "rc-service"]:
        executable(tools / cmd, "exit 99")
    executable(tools / "id", "echo 0")
    executable(tools / "uname", "echo x86_64")
    executable(tools / "flock", ":")
    executable(tools / "su", "printf 'CUDA0\\tNVIDIA\\n'")
    executable(tools / "mv", """if [ "$1" = -Tf ]; then
        python3 -c 'import sys,os;os.replace(*sys.argv[1:])' "$2" "$3"
    else /bin/mv "$@"; fi""")
    executable(tools / "stat", 'wc -c < "$3" | tr -d " "')
    executable(tools / "local-ai-image-cuda", """
        mkdir "$1/engine"
        touch "$1/engine/sd-cli" "$1/engine/sd-server"
        chmod 755 "$1"/engine/sd-*
    """)
    executable(tools / "local-ai-image-run", ":")
    (tools / "local-ai-strata-models.txt").write_bytes((src / "local-ai-strata-models.txt").read_bytes())
    rows = []
    for part in ("dit", "llm", "vae"):
        payload = part.encode()
        (cache / part).write_bytes(payload)
        rows.append(f"{part} repo rev {part} {len(payload)} {hashlib.sha256(payload).hexdigest()}")
    (tools / "local-ai-z-image.txt").write_text("\n".join(rows) + "\n")
    env = dict(os.environ, PATH=f"{tools}:{os.environ['PATH']}")

    def run(name, success=True):
        result = subprocess.run([tools / "install-image", "--activate", name, cache],
                                env=env, text=True, capture_output=True)
        assert (result.returncode == 0) == success, (result.stdout, result.stderr)
        return result.stdout

    current = base / "image/current"
    (cache / "dit").write_bytes(b"bad")
    run("z-image", False)
    assert not current.exists()
    (cache / "dit").write_bytes(b"dit")
    result = run("z-image")
    assert result.splitlines() == ["prepare -1", "image-engine -1", "model -1", "verify -1", "ready 100"]
    assert json.loads((current / "images.json").read_text())["model_name"] == "z-image-turbo"
    previous = current.resolve()
    assert "model -1" not in run("z-image")
    assert previous == current.resolve()
    run("image", False)
    run("../invalid", False)
    assert previous == current.resolve() and not (root / "data/model-id").exists()
    # 模擬另一個已安裝的具名套件，確認切換不依賴本地對話模型。
    import shutil
    other = previous.parent / "bundle.second"
    shutil.copytree(previous, other)
    info = json.loads((other / "images.json").read_text())
    info["model_name"] = "qwen-image-2.1-turbo"
    info["exe"] = str(other / "run")
    (other / "images.json").write_text(json.dumps(info))
    (base / "image/image").symlink_to(other)
    assert "model -1" not in run("image")
    assert current.resolve() == other
    run("z-image")
    assert current.resolve() == previous
    print("生圖應用程式安裝、權重驗證、重用與失敗保留通過")
