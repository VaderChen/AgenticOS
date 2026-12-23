"""Apple 使用者空間的獨立 Linux 瀏覽器工作階段。"""
from collections import OrderedDict
import json
import mmap
import os
from pathlib import Path
import socket
import struct
import tempfile

from browser_archive import preferred, revision
from native_memory import FileSnapshot, clone_private_mapping, private_segment, snapshot_file
from network import UnixStream

ARCHIVE = preferred(Path(__file__).with_name("BrowserRuntime.tar.gz"), "BrowserRuntime")
FILE_IMAGE_LIMIT = 96 * 1024 * 1024


def directory(parent, name):
    for part in name.split("/"):
        parent = parent / part
        if parent.is_symlink():
            raise ValueError("瀏覽器目錄不可為符號連結")
        parent.mkdir(exist_ok=True)
    return parent


def browser_defaults(data):
    marker = data / ".agenticos-defaults-v1"
    path = directory(data, "Default") / "Preferences"
    if marker.exists() or marker.is_symlink() or path.is_symlink():
        return
    try:
        prefs = json.loads(path.read_text()) if path.exists() else {}
        intl = prefs.setdefault("intl", {})
        keys = ("selected_languages", "accept_languages")
        if all(intl.get(k, "") in ("", "en-US", "en-US,en") for k in keys):
            for key in keys:
                intl[key] = "en-US,en,zh-TW,zh-CN,ja,ko,es,fr,de,it,pt-BR,ru,ar,hi,id,vi,th"
        if "homepage" not in prefs and "homepage_is_newtabpage" not in prefs:
            prefs.update(homepage="https://www.google.com/", homepage_is_newtabpage=False)
            prefs.setdefault("browser", {}).setdefault("show_home_button", True)
        with tempfile.NamedTemporaryFile("w", dir=path.parent, delete=False) as out:
            json.dump(prefs, out)
        os.replace(out.name, path)
        marker.touch(exist_ok=False)
    except (AttributeError, ValueError, OSError):
        return


def install(profile, unpack):
    root = directory(profile, "Browser")
    # 桌面已持有此環境的排他鎖，只有完整解開後才發布新版本。
    version = revision(ARCHIVE)
    system = root / ("runtime-" + version)
    if system.is_symlink():
        raise ValueError("無效的瀏覽器目錄")
    if not system.is_dir():
        from runtime_files import clone_runtime
        if not clone_runtime(profile, system, ARCHIVE.parent, version):
            with tempfile.TemporaryDirectory(dir=root) as temporary:
                unpack(ARCHIVE, temporary)
                Path(temporary).rename(system)
    directory(root, "opt")
    for name, target in (("usr", "usr"), ("lib", "usr/lib"), ("bin", "usr/bin"),
                         ("opt/google", "opt/google"), ("etc", "etc")):
        link = root / name
        relative = os.path.relpath(system / target, link.parent)
        if link.is_symlink() and os.readlink(link) == relative:
            continue
        with tempfile.TemporaryDirectory(dir=root) as temporary:
            new = Path(temporary) / "link"
            new.symlink_to(relative)
            new.replace(link)
    for name in ("tmp/.X11-unix", "var/lib/xkb", "var/tmp", "dev/shm", "run", "proc", "root"):
        directory(root, name)
    (root / "tmp").chmod(0o1777)
    (root / "tmp/.X11-unix").chmod(0o1777)
    data = directory(root, "home/browser/Profile")
    browser_defaults(data)
    for name in ("SingletonCookie", "SingletonLock", "SingletonSocket"):
        if (data / name).is_symlink():
            (data / name).unlink()
    return root


class BrowserSession:
    def __init__(self, server):
        self.images = {}
        self.file_images = OrderedDict()
        self.file_image_bytes = 0
        self.server_pid = server.pid
        self.chrome_pid = None
        self.endpoint = None
        self.cookie = None

    def map_runtime_file(self, process, file, info, length, offset):
        """每個程序取得自己的映射，快取原始頁面不交給客體寫入。"""
        if (not 65536 <= length <= FILE_IMAGE_LIMIT or not info.st_nlink
                or file.volume is not None or offset >= info.st_size
                or not file.path.startswith(("/usr/lib/", "/lib/", "/opt/google/chrome/"))
                or process.fd_status_flags(file) & os.O_ACCMODE != os.O_RDONLY):
            return process.map_private_file(file.host, length, offset)

        key = (info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_ctime_ns,
               offset, length)
        image = self.file_images.get(key)
        size = min(length, info.st_size - offset)
        if image is not None:
            copy = image.mapping() if isinstance(image, FileSnapshot) else clone_private_mapping(image)
            if copy is not None:
                self.file_images.move_to_end(key)
                return copy, size
            return process.map_private_file(file.host, length, offset)

        # 大型資源按需載入。小檔、未對齊、尾部留白過長或無法複製時沿用匿名頁。
        copy = None
        if length >= 1 << 20 and not offset % mmap.ALLOCATIONGRANULARITY and length - size <= 256 * 1024:
            snapshot = snapshot_file(process.profile, file.host, info, offset + length)
            if snapshot is not None:
                image = FileSnapshot(snapshot, length, offset)
                copy = image.mapping()
                if copy is None:
                    image.close()
        if copy is None:
            image, actual = process.map_private_file(file.host, length, offset)
            if actual != size:
                return image, actual
            copy = clone_private_mapping(image)
            if copy is None:
                return image, actual
        while self.file_image_bytes + length > FILE_IMAGE_LIMIT:
            _, oldest = self.file_images.popitem(last=False)
            self.file_image_bytes -= len(oldest)
            oldest.close()
        self.file_images[key] = image
        self.file_image_bytes += length
        return copy, size

    def map_segment(self, process, stream, left, length, flags, displacement, offset, size):
        # 保留私有快照，來源遭截短時也不會讓宿主收到匯流排錯誤。
        info = os.fstat(stream.fileno())
        key = (info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_ctime_ns,
               length, displacement, offset, size)
        image = self.images.get(key)
        if image is None:
            image = private_segment(process.profile, stream.fileno(), info, length, displacement, offset, size)
            if image is None:
                image = mmap.mmap(-1, length, flags=mmap.MAP_PRIVATE, prot=mmap.PROT_READ | mmap.PROT_WRITE)
                stream.seek(offset)
                with memoryview(image)[displacement:displacement + size] as dest:
                    if stream.readinto(dest) != size:
                        raise ValueError("瀏覽器映像不完整")
            self.images[key] = image
        process.map_backing(left, length, flags, image, owns_mapping=False, readonly_file=True)

    def start(self, server, fd, unpack):
        print("apple_browser_start", file=server.diagnostics, flush=True)
        server.root = install(server.profile, unpack)
        server.cwd = "/"
        server.unix_names = {}
        server.unix_pending = [0]
        token = os.urandom(12).hex()
        display = str(100 + int(token[:4], 16) % 900)
        auth = "/tmp/" + token + ".auth"
        self.rfb = "/tmp/" + token + ".rfb"
        cookie = server.host_path(auth)
        fields = (b"", display.encode(), b"MIT-MAGIC-COOKIE-1", os.urandom(16))
        with cookie.open("xb") as stream:
            self.cookie = cookie
            cookie.chmod(0o600)
            stream.write(b"\xff\xff" + b"".join(struct.pack(">H", len(x)) + x for x in fields))
        libs = "/usr/lib/aarch64-linux-gnu:/opt/google/chrome"
        mesa = server.mesa.install(server)
        if mesa:
            libs += ":" + mesa + "/lib"
        self.env = ["HOME=/home/browser", "LANG=C", "TMPDIR=/tmp", "PATH=/usr/bin:/bin",
                    "DISPLAY=:" + display, "XAUTHORITY=" + auth, "LD_LIBRARY_PATH=" + libs]
        path = "/usr/bin/Xtigervnc"
        args = [path, ":" + display, "-geometry", "960x520", "-depth", "24", "-s", "0",
                "-nolisten", "tcp", "-auth", auth, "-rfbport", "-1", "-rfbunixpath", self.rfb,
                "-rfbunixmode", "0600", "-SecurityTypes", "None"]
        server.load(server.host_path(path), args, self.env, path)
        self.endpoint = socket.socket(fileno=os.dup(fd))

    def advance(self, server):
        node = server.unix_names.get(self.rfb[1:])
        listener = node and node.listener
        if not listener or listener.limit is None:
            return
        if listener.creator != (server.pid_ns, server.internal_pid()):
            raise ValueError("無效的顯示服務")
        # 桌面的 socketpair 已連線，直接交給客體 accept，避免額外的轉送程序。
        if UnixStream(True, self.endpoint).enqueue(server, -1, None, node):
            raise ValueError("無法連接瀏覽器視窗")
        self.endpoint = None
        print("apple_browser_connected", file=server.diagnostics, flush=True)
        path = "/opt/google/chrome/chrome"
        home = "/home/browser/index.html"
        # 先載入目前的分頁，避免網址列建議的 WebUI 搶先占用渲染程序。
        disabled = ("SpareRendererForSitePerProcess", "OptimizationHints", "OptimizationGuideOnDeviceModel",
                    "PreloadTopChromeWebUI", "WebUIOmniboxPopup", "WebUIOmniboxFullPopup", "WebUIOmniboxAimPopup")
        args = [path, "--ozone-platform=x11", "--disable-gpu", "--disable-software-rasterizer",
                "--renderer-process-limit=2", "--disable-search-engine-choice-screen", "--new-window",
                "--disable-features=" + ",".join(disabled),
                "--disable-background-networking", "--disable-extensions",
                "--disable-component-extensions-with-background-pages", "--disable-component-update",
                "--disable-default-apps", "--disable-sync", "--no-first-run", "--no-default-browser-check",
                "--user-data-dir=/home/browser/Profile", "--window-position=0,0", "--window-size=960,520",
                "file://" + home if server.host_path(home).is_file() else "https://www.google.com/"]
        browser = server.new_process(next(server.identifiers), server.pid, primary=True)
        try:
            browser.load(browser.host_path(path), args, self.env, path)
        except Exception:
            browser.close_process()
            raise
        self.chrome_pid = browser.pid
        server.processes[browser.pid] = browser
        print("apple_browser_loaded", file=server.diagnostics, flush=True)

    def close(self):
        # 仍存在的客體映射各自持有參照，直到最後一個程序解除映射。
        self.images.clear()
        for image in self.file_images.values():
            image.close()
        self.file_images.clear()
        self.file_image_bytes = 0
        if self.endpoint is not None:
            self.endpoint.close()
            self.endpoint = None
        if self.cookie is not None:
            try:
                self.cookie.unlink(missing_ok=True)
            except OSError:
                pass
            self.cookie = None
