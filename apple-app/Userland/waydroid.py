"""macOS ARM64 的 Waydroid 視窗。只有主桌面可傳入已開啟的客體檔案。"""
import os
import hashlib
import signal
import socket
import stat
import re
import unicodedata
import sys
import time
from pathlib import Path

_clonefile = None
if sys.platform == 'darwin':
    import ctypes
    _clonefile = getattr(ctypes.CDLL(None), 'clonefile', None)
    if _clonefile:
        _clonefile.argtypes = (ctypes.c_char_p, ctypes.c_char_p, ctypes.c_uint32)


def install_font(file, out, checksum):
    """同一 APFS 卷宗優先使用寫入時複製。各桌面保留自己的權限及檔案。"""
    import shutil
    # CLONE_NOOWNERCOPY，目的檔的擁有者由目前使用者決定。
    cloned = _clonefile is not None and _clonefile(os.fsencode(file), os.fsencode(out), 2) == 0
    if not cloned:
        shutil.copyfile(file, out)
    out.chmod(0o444)
    digest = hashlib.sha256()
    with out.open('rb') as stream:
        for block in iter(lambda: stream.read(256 * 1024), b''):
            digest.update(block)
    if digest.hexdigest() != checksum:
        raise OSError("字型摘要不符")
    return cloned


def prepare_desktop(root, width, height):
    import tempfile
    from guest_identity import directory, replace
    home = Path(os.environ["AGENTICOS_WAYDROID_HOME"])
    if not home.is_absolute() or home.stat().st_uid != os.getuid() or home.stat().st_mode & 0o022:
        raise PermissionError("Waydroid 目錄權限不安全")
    # 建立環境時僅安裝一次。Waydroid 之後直接唯讀掛載這個桌面目錄。
    fonts = directory(directory(directory(root, "usr"), "share"), "fonts")
    target = fonts / "android"
    if not target.exists() and not target.is_symlink():
        manifest = (home / "font-list").read_bytes()
        catalog = home / ("fonts-" + hashlib.sha256(manifest).hexdigest())
        with tempfile.TemporaryDirectory(dir=fonts) as tmp:
            source = Path(tmp) / "android"
            source.mkdir()
            for row in manifest.decode().splitlines():
                checksum, name = row.split("  ",1)
                if name != Path(name).name or not name.endswith((".ttf", ".ttc", ".otf")):
                    raise OSError("字型名稱錯誤")
                file = catalog / name
                out = source / name
                if file.is_symlink():
                    link = os.readlink(file)
                    if link != Path(link).name or link in ("..", "."):
                        raise OSError("字型別名錯誤")
                    out.symlink_to(link)
                else:
                    install_font(file, out, checksum)
            # 9p 會原樣呈現目錄權限。即使 Mac 使用嚴格 umask，Android 非 root 程序也要能讀取。
            source.chmod(0o755)
            source.rename(target)
    # 僅提供已簽署的帳號元件。簽署金鑰和 Android 私有帳號資料均不匯出。
    account = home / "Google.apk"
    if account.is_file() and not account.is_symlink():
        managed = directory(directory(directory(root,"opt"), "agenticos"), "accounts")
        managed.chmod(0o755)
        replace(managed / "Google.apk", account.read_bytes())
    if (home / "compact/initrd.gz").is_file():
        desktop = directory(directory(directory(root, "home"), "agenticos"), "Desktop")
        try:
            with (desktop / "Google Play.android").open("xb") as f:
                f.write(b"AOSAPP1\ncom.android.vending\n")
                icon = home / "store.rgba"
                if icon.is_file() and icon.stat().st_size == 96 * 96 * 4:
                    f.write(icon.read_bytes())
        except FileExistsError:
            pass
    seed_layout(root, width, height)


def update_shortcuts(desktop, records):
    """以已開啟的客體目錄為界。套件名稱和顯示名稱均不解析為路徑或命令。"""
    import secrets
    pos = 0
    for _ in range(96):
        if pos == len(records):
            return
        length, size = records[pos:pos+2]
        pos += 2
        package = records[pos:pos+length]
        pos += length
        title = records[pos:pos+size].decode("utf-8")
        pos += size
        icon = records[pos:pos+36864]
        pos += 36864
        if (len(icon) != 36864 or not re.fullmatch(rb"[A-Za-z][A-Za-z0-9_]*(\.[A-Za-z][A-Za-z0-9_]*)+", package)):
            raise ValueError("應用程式清單無效")
        title = "".join(c for c in title if c not in '/\\:' and unicodedata.category(c)[0] != 'C').strip(" .")
        if package == b"com.android.vending":
            title = "Google Play"
        if not title:
            title = package.decode("ascii")[:80]
        header = b"AOSAPP1\n" + package + b"\n"
        payload = header + icon
        for suffix in ("", " (" + hashlib.sha256(package).hexdigest()[:8] + ")"):
            name = title + suffix + ".android"
            try:
                fd = os.open(name, os.O_RDONLY | os.O_NONBLOCK | os.O_NOFOLLOW, dir_fd=desktop)
            except FileNotFoundError:
                existing = None
            except OSError:
                continue
            else:
                try:
                    info = os.fstat(fd)
                    if not stat.S_ISREG(info.st_mode) or info.st_size not in (len(header), len(payload)):
                        continue
                    existing = os.read(fd, len(payload))
                    if existing == payload:
                        break
                    if not existing.startswith(header):
                        continue
                finally:
                    os.close(fd)
            temp = ".aos-" + secrets.token_hex(12)
            fd = os.open(temp, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o644, dir_fd=desktop)
            try:
                with os.fdopen(fd, "wb") as f:
                    f.write(payload)
                if existing is None:
                    os.link(temp, name, src_dir_fd=desktop, dst_dir_fd=desktop)
                elif os.path.samestat(info, os.stat(name, dir_fd=desktop, follow_symlinks=False)):
                    os.replace(temp, name, src_dir_fd=desktop, dst_dir_fd=desktop)
                break
            finally:
                try:
                    os.unlink(temp, dir_fd=desktop)
                except FileNotFoundError:
                    pass
    if pos != len(records):
        raise ValueError("應用程式過多")


def seed_layout(root, width, height):
    if Path(__file__).with_name("waydroid-native-layout").is_file():
        return
    # 舊發行套件的內框在內容外另留左右各 4、上下各 2。只在首次開啟前建立預設值。
    from guest_identity import directory
    area = max(1, height - 112)
    units = min(60, max(1, min((area - 44) // 16, (width - 20) // 9)))
    w, h = 9 * units + 12, 16 * units + 44
    if w < 320 or h < 220:
        w = max(320, w)
        h = min(592, area)
    folder = directory(directory(root, "root"), ".agenticos-windows")
    try:
        with (folder / "android").open("x") as file:
            file.write(f"v1 floating {max(0,(width-w)//2)} {max(0,(area-h)//2)} {w} {h}\n")
    except FileExistsError:
        pass


def window_channel(guest, endpoint):
    # 只調整這一對視窗通道。桌面每次最多收 256 KiB，避免短讀反覆跨越客體邊界。
    def reserve(fd, option):
        try:
            with socket.fromfd(fd, socket.AF_UNIX, socket.SOCK_STREAM) as channel:
                if channel.getsockopt(socket.SOL_SOCKET, option) < 256 * 1024:
                    channel.setsockopt(socket.SOL_SOCKET, option, 256 * 1024)
        except OSError:
            pass  # 系統限制較小時仍可分段收送。

    reserve(endpoint, socket.SO_SNDBUF)
    peer = getattr(guest.descriptor(0).device, "peer", None)
    if peer is not None:
        for process in guest.processes.values():
            for table in process.descriptor_tables():
                for file in table.values():
                    if file.device is peer:
                        reserve(file.host, socket.SO_RCVBUF)
                        return


def launch(guest, endpoint, path):
    import threading
    import subprocess
    home = Path(os.environ["AGENTICOS_WAYDROID_HOME"])
    if not home.is_absolute() or home.stat().st_uid != os.getuid() or home.stat().st_mode & 0o022:
        raise PermissionError("Waydroid 執行環境的權限不安全")
    suffix = Path(path).suffix.lower()
    if not path.startswith("/") or suffix not in (".apk", ".xapk", ".android"):
        raise ValueError("套件路徑錯誤")
    source = os.open(guest.host_path(path), os.O_RDONLY | os.O_NONBLOCK | guest_nofollow())
    try:
        info = os.fstat(source)
        limit = 37128 if suffix == ".android" else 768 * 1024 * 1024
        if not stat.S_ISREG(info.st_mode) or not 0 < info.st_size <= limit:
            raise ValueError("套件大小錯誤")
        # 宿主只接收已開啟的描述元。客體不能指定主機命令、參數、路徑或環境變數。
        env = {"PATH": "/usr/bin:/bin", "TMPDIR": "/tmp"}
        env["AGENTICOS_ANDROID_DESKTOP"] = str(guest.root / "home/agenticos/Desktop")
        for key in ("AGENTICOS_WAYDROID_MEMORY_MB", "AGENTICOS_WAYDROID_CPUS", "AGENTICOS_WAYDROID_SHARED_FRAMES",
                    "AGENTICOS_WAYDROID_DYNAMIC_MEMORY", "AGENTICOS_WAYDROID_SERVICES",
                    "AGENTICOS_VIDEO_TRACE", "AGENTICOS_BALLOON_TRACE"):
            if key in os.environ:
                env[key] = os.environ[key]
        fonts = guest.root / "usr/share/fonts/android"
        if fonts.is_dir() and fonts.resolve() == fonts and fonts.stat().st_mode & 0o005 == 0o005:
            env["AGENTICOS_WINDOW_FONTS"] = str(fonts)
        mode = "online" if os.environ.get("AGENTICOS_WAYDROID_NETWORK") == "1" else "offline"
        locale = guest.desktop_input.locale
        profile = hashlib.sha256(os.fsencode(guest.profile)).hexdigest()
        if os.environ.get("AGENTICOS_WAYDROID_EPHEMERAL") == "1":
            profile = ""
        window_channel(guest, endpoint)
        process = subprocess.Popen(["/usr/bin/python3", "-I", "-B", __file__, str(home),
                                    str(source), suffix, mode, locale, profile], stdin=endpoint, start_new_session=True,
                                   pass_fds=(source,), env=env)
        threading.Thread(target=process.wait, daemon=True).start()
    finally:
        os.close(source)


def guest_nofollow():
    return getattr(os, "O_NOFOLLOW_ANY", 0x20000000)


def machine(mode, channel, profile=""):
    if mode not in ("online", "offline"):
        raise ValueError("Waydroid 網路模式錯誤")
    compact = Path("compact/initrd.gz").is_file()
    managed = compact and all(Path(p).is_file() for p in ("aos-launch", "aos-audio-service", "aos-memory"))
    minimum = 1920 if managed else 2048
    memory = int(os.getenv("AGENTICOS_WAYDROID_MEMORY_MB", str(minimum if compact else 4096)))
    # Android 16 視窗的解碼回傳與桌面合成同時進行，舊版精簡映像維持原配置。
    cpus = int(os.getenv("AGENTICOS_WAYDROID_CPUS", "3" if compact and not managed else "4"))
    if not (minimum <= memory <= 16384 and 1 <= cpus <= 8):
        raise ValueError("Waydroid 資源設定超出範圍")
    kernel, initrd = ("compact/Image", "compact/initrd.gz") if compact else ("Image", mode + ".gz")
    # 診斷時可以恢復原本的自動啟動規則，不將任意環境字串交給核心。
    services = " aos.services=full" if managed and os.getenv("AGENTICOS_WAYDROID_SERVICES") == "full" else ""
    command = ["./qemu", "-accel", "hvf", "-machine", "virt,highmem=on", "-cpu", "host",
               "-m", str(memory), "-smp", str(cpus), "-nodefaults", "-display", "none",
               "-serial", "stdio", "-monitor", "none", "-nic",
               "user,model=virtio-net-pci,ipv6=off" if mode == "online" else "none",
               "-no-reboot", "-kernel", kernel, "-initrd", initrd, "-append",
               f"console=ttyAMA0 rdinit=/diag panic=2 psi=1 loglevel=1 aos.epoch={int(time.time())} aos.window=1 aos.net={mode}{services}",
               "-device", "virtio-serial-pci", "-chardev",
               f"socket,id=app,path={channel},server=on,wait=on",
               "-device", "virtserialport,chardev=app,name=os.agentic.window",
               "-device", "virtio-rng-pci"]
    if compact:
        command.extend(["-device", "virtio-balloon-pci,free-page-reporting=on"])
        disks = (("root", "compact/root.qcow2"), ("apps", "system-apps.img"),
                 ("system", "compact/system.qcow2"), ("vendor", "compact/vendor.qcow2"), ("data", "data.img"))
    else:
        disks = (("root", "root.qcow2"), ("modules", "boot/modloop-lts"), ("system", "system.img"),
                        ("vendor", "vendor.img"), ("data", "data.img"), ("apps", "system-apps.img"))
    for name, image in disks:
        fmt = "qcow2" if image.endswith(".qcow2") else "raw"
        flags = "snapshot=on" if name in ("root", "data") else "readonly=on"
        if name == "data" and profile:
            image = "profiles/" + profile + "/data.qcow2"
            fmt, flags = "qcow2", "cache=writeback"
        command.extend(["-drive", f"if=none,id={name},file={image},format={fmt},{flags}",
                        "-device", "virtio-blk-pci,drive=" + name])
    fonts = os.environ.get("AGENTICOS_WINDOW_FONTS")
    if fonts:
        export = fonts.replace(",", ",,")
        command.extend(["-fsdev", f"local,id=fonts,path={export},security_model=none,readonly=on",
                        "-device", "virtio-9p-pci,fsdev=fonts,mount_tag=aosfonts"])
    if compact and Path("aos-launch").is_file():
        command.insert(0, "./aos-launch")
    return command


def stop(proc):
    import subprocess
    if proc is None:
        return
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=4)
        except subprocess.TimeoutExpired:
            proc.kill()
    proc.wait()


def frame_channel():
    """每次執行各自建立通道。建立後立刻解除名稱，最後一份映射關閉即回收。"""
    if (sys.platform != "darwin" or not Path("frame-pci-v1").is_file()
            or os.getenv("AGENTICOS_WAYDROID_SHARED_FRAMES") == "0"):
        return ()
    try:
        import _posixshmem
        name = "/aos-frame-" + os.urandom(8).hex()
        fd = _posixshmem.shm_open(name, os.O_CREAT | os.O_EXCL | os.O_RDWR, 0o600)
        try:
            _posixshmem.shm_unlink(name)
            os.ftruncate(fd, 8 << 20)
            info = os.fstat(fd)
            if fd >= 3 and info.st_size == 8 << 20 and not stat.S_IFMT(info.st_mode) and not info.st_nlink:
                return (fd,)
        except BaseException:
            os.close(fd)
            raise
        os.close(fd)
    except (ImportError, OSError):
        pass
    return ()


def serve(home, source, suffix, mode, locale, profile=""):
    import shutil
    import subprocess
    import tempfile
    def interrupt(signum, frame):
        raise SystemExit(128 + signum)
    for sig in (signal.SIGINT, signal.SIGHUP, signal.SIGTERM):
        signal.signal(sig, interrupt)
    os.chdir(home)
    os.umask(0o077)
    machine_proc = worker = None
    if profile:
        import fcntl
        if len(profile) != 64 or any(c not in "0123456789abcdef" for c in profile):
            raise ValueError("環境代碼格式錯誤")
        directory = Path("profiles") / profile
        directory.mkdir(mode=0o700, parents=True, exist_ok=True)
        lock = (directory / "session.lock").open("a")
        # 關窗後可能還在同步資料，同一份資料分區只允許一個寫入者。
        fcntl.flock(lock, fcntl.LOCK_EX)
        disk = directory / "data.qcow2"
        if not disk.exists():
            subprocess.run(["./qemu-img", "create", "-q", "-f", "qcow2", "-F", "raw",
                            "-b", "../../data.img", str(disk)], check=True)
    else:
        directory = Path(".")
    with tempfile.TemporaryDirectory(prefix="aos-", dir="/tmp") as folder, socket.socket(fileno=0) as desktop:
        desktop.setblocking(True)
        path = Path(folder) / ("app" + suffix)
        with os.fdopen(int(source), "rb") as src, path.open("xb") as dst:
            shutil.copyfileobj(src, dst, 1024 * 1024)
        channel = str(Path(folder) / "window")
        catalog = Path(folder) / "catalog"
        worker_env = {"AGENTICOS_WAYDROID_SOCKET": channel, "AGENTICOS_DESKTOP_LOCALE": locale}
        if Path("compact/initrd.gz").is_file():
            worker_env.update(AGENTICOS_WAYDROID_V2="1", AGENTICOS_WAYDROID_CATALOG=str(catalog))

        def refresh():
            if not catalog.exists():
                return
            pending = catalog.with_suffix(".pending")
            try:
                catalog.rename(pending)
                desktop = os.environ.get("AGENTICOS_ANDROID_DESKTOP")
                if desktop and pending.stat().st_size <= 96 * (36864+255+160+2):
                    fd = os.open(desktop, os.O_RDONLY | os.O_DIRECTORY | guest_nofollow())
                    try:
                        update_shortcuts(fd, pending.read_bytes())
                    finally:
                        os.close(fd)
            except (ValueError, OSError) as error:
                print("捷徑更新失敗", type(error).__name__, file=log)

        # QEMU 的序列埠可能分段輸出一行。加速器共用另一個檔案，避免打斷序列埠訊息。
        with (directory / "window.log").open("w") as log, (directory / "hardware.log").open("w") as hw:
            command = machine(mode, channel, profile)
            frames = frame_channel()
            try:
                if frames:
                    command += ["-device", f"aos-frame,fd={frames[0]}"]
                    worker_env["AGENTICOS_FRAME_FD"] = str(frames[0])
                machine_proc = subprocess.Popen(command, stdin=subprocess.DEVNULL,
                                                stdout=log, stderr=hw, pass_fds=frames)
                print("QEMU_PID", machine_proc.pid, file=log, flush=True)
                deadline = time.monotonic() + 8
                while not os.path.exists(channel):
                    if machine_proc.poll() is not None or time.monotonic() > deadline:
                        raise RuntimeError("無法啟動 ARM64 核心")
                    time.sleep(.025)
                worker = subprocess.Popen(["./agenticos", "--android-worker", path], stdin=desktop,
                                          env=worker_env, pass_fds=frames,
                                          stdout=hw, stderr=hw)
                while worker.poll() is None and machine_proc.poll() is None:
                    try:
                        if not desktop.recv(1, socket.MSG_PEEK | socket.MSG_DONTWAIT):
                            # 工作程序送出關窗事件並讀完最後的畫格，避免中途截斷 virtio。
                            try:
                                worker.wait(timeout=6)
                            except subprocess.TimeoutExpired:
                                pass
                            break
                    except BlockingIOError:
                        pass
                    refresh()
                    time.sleep(.1)
            finally:
                for fd in frames:
                    os.close(fd)
                for sig in (signal.SIGINT, signal.SIGHUP, signal.SIGTERM):
                    signal.signal(sig, signal.SIG_IGN)
                stop(worker)
                refresh()
                if machine_proc and machine_proc.poll() is None:
                    try:
                        machine_proc.wait(timeout=12)
                    except subprocess.TimeoutExpired:
                        pass
                stop(machine_proc)
                print("QEMU_EXIT", machine_proc.returncode if machine_proc else None, file=log, flush=True)


if __name__ == "__main__":
    serve(*sys.argv[1:])
