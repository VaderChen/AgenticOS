"""使用已建好的桌面資源與正式連結清單，替換測試面板與輸入來源。"""
import argparse
from pathlib import Path
import shlex
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("arch", choices=("X64", "ARM64"))
parser.add_argument("output")
parser.add_argument("--objects", type=Path, default=Path("build"))
parser.add_argument("--resources", type=Path, default=Path("build"))
args = parser.parse_args()
triple = {"X64": "x86_64", "ARM64": "aarch64"}[args.arch]
lines = Path("scripts/build-linux-desktop.sh").read_text().splitlines()
link, = [line for line in lines if line.startswith("zig cc ") and "kernel/desktop.c" in line]
command = shlex.split(link.replace("$arch", args.arch).replace("$triple", triple))
for name in ("assets", "desktop-policy"):
    obj = f"{name}-{args.arch}.o"
    command[command.index("build/" + obj)] = str(args.objects / obj)
if args.resources != Path("build"):
    command[2:2] = ["-iquote", str(args.resources)]
command[command.index("kernel/desktop.c")] = "tests/yourdesk_chat_smoke.c"
command.remove("kernel/drivers/serial.c")
command[command.index("-o") + 1] = args.output
with tempfile.TemporaryDirectory() as work:
    platform = str(Path(work) / "platform.o")
    flags = command[:command.index("linux/ui/font.c")]
    subprocess.run(flags + [
        "-Dmain=aos_launch_platform",
        "-Dlinux_shared_frame_size=physical_shared_frame_size",
        "-Dlinux_read_shared_panel=physical_read_shared_panel",
        "-c", "linux/shell/platform.c", "-o", platform,
    ], check=True)
    command[command.index("linux/shell/platform.c")] = platform
    subprocess.run(command, check=True)
