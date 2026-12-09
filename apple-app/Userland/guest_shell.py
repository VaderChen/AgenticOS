"""為尚無 shell 的 ARM64 環境補齊 Alpine 的基本命令。"""

import hashlib
import os
from pathlib import Path
import shutil
import tempfile


def install_shell(guest, source):
    binary = source / "busybox"
    if not binary.is_file():
        return
    tag = hashlib.sha256((source / "source.txt").read_bytes()).hexdigest()
    receipt = guest.profile / "shell-receipt"
    if receipt.is_file() and receipt.read_text() == tag:
        return

    def new_file(path):
        name = Path(path)
        parent = guest.host_path(str(name.parent))
        parent.mkdir(parents=True, exist_ok=True)
        return parent / name.name

    target = new_file("/bin/busybox")
    if not os.path.lexists(target):
        with tempfile.NamedTemporaryFile(dir=target.parent, prefix=".agenticos-busybox-") as output:
            with binary.open("rb") as packaged:
                shutil.copyfileobj(packaged, output)
                output.flush()
                os.fchmod(output.fileno(), 0o755)
            try:
                os.link(output.name, target)
            except FileExistsError:
                pass
    paths = (source / "links").read_text().splitlines() + ["bin/sh"]
    for path in paths:
        if not path or path.startswith("/") or ".." in Path(path).parts:
            raise ValueError("BusyBox 命令位置無效")
        link = new_file(path)
        if link != target:
            try:
                link.symlink_to(os.path.relpath(target, link.parent))
            except FileExistsError:
                pass

    defaults = {
        "/etc/passwd": "root:x:0:0:root:/root:/bin/sh\nagenticos:x:1000:1000:AgenticOS:/home/agenticos:/bin/sh\n",
        "/etc/group": "root:x:0:\ntty:x:5:\nagenticos:x:1000:\n",
    }
    for path, data in defaults.items():
        try:
            with new_file(path).open("x") as file:
                file.write(data)
        except FileExistsError:
            pass
    for name in ("/home/agenticos", "/tmp"):
        guest.host_path(name).mkdir(parents=True, exist_ok=True)
    receipt.write_text(tag)
