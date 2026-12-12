"""把建置機的 FFmpeg 與非系統相依庫複製到 App，再修正路徑並簽章。"""
import os
from pathlib import Path
import shutil
import subprocess
import sys

bundle = Path(sys.argv[1])
helper = bundle / "Helpers" / "ffmpeg"
frameworks = bundle / "Frameworks"
identity = os.getenv("EXPANDED_CODE_SIGN_IDENTITY") or "-"
sources = {}
candidates = [os.getenv("AGENTICOS_FFMPEG"), "/opt/homebrew/bin/ffmpeg",
              "/usr/local/bin/ffmpeg", "/opt/local/bin/ffmpeg", shutil.which("ffmpeg")]
binary = next((Path(p) for p in candidates if p and os.access(p, os.X_OK)), None)
if binary is None:
    sys.exit("error: 請安裝 FFmpeg 或設定 AGENTICOS_FFMPEG，以支援 MKV 播放")


def embed(source, target):
    source = source.resolve(strict=True)
    if target in sources:
        if sources[target] != source:
            sys.exit("error: FFmpeg 相依庫名稱衝突 " + target.name)
        return
    sources[target] = source
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, target)
    target.chmod(0o755)
    edits = []
    if target != helper:
        edits.extend(["-id", "@loader_path/" + target.name])
    lines = subprocess.check_output(["otool", "-L", str(source)], text=True).splitlines()
    for line in lines[1:]:
        if not line.startswith("\t"):
            continue
        name = line.strip().split(" (compatibility version")[0]
        if name.startswith(("/System/Library/", "/usr/lib/")):
            continue
        if target != helper and Path(name).name == target.name:
            continue
        path = Path(name.replace("@loader_path/", str(source.parent) + "/")
                        .replace("@executable_path/", str(binary.parent) + "/"))
        if not path.is_absolute():
            sys.exit("error: 無法解析相依路徑，請指定靜態 FFmpeg " + name)
        library = frameworks / path.name
        embed(path, library)
        edits.extend(["-change", name, "@loader_path/" + os.path.relpath(library, target.parent)])
    if edits:
        subprocess.run(["install_name_tool", *edits, str(target)], check=True)
    subprocess.run(["codesign", "--force", "--sign", identity, str(target)], check=True)


embed(binary, helper)
subprocess.run([str(helper), "-version"], check=True, stdout=subprocess.DEVNULL)
print("FFmpeg 及相依庫驗證通過", len(sources))
