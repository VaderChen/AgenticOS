"""交叉編譯 Apple 相容層使用的 Linux ARM64 Mesa Venus 與 Zink 驅動。"""

import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
from urllib.request import urlopen


RECIPE = Path(__file__).resolve().parent
PATCH = RECIPE / "venus-panel.patch"
ZINK_PATCH = RECIPE / "zink-apple.patch"
HEADER = RECIPE.parents[1] / "Guest" / "agenticos-fb-present.h"
MESA = "mesa-25.0.7"
MESA_URL = "pool/main/m/mesa/mesa_25.0.7.orig.tar.xz"
MESA_SHA256 = "592272df3cf01e85e7db300c449df5061092574d099da275d19e97ef0510f8a6"
DEBIAN_MESA_URL = "pool/main/m/mesa/mesa_25.0.7-2+deb13u1.debian.tar.xz"
DEBIAN_MESA_SHA256 = "7ea51db6f4c6a39d28269975b7f652e37333a283819557c5901cbd3eccee446a"
DRM_URL = "pool/main/libd/libdrm/libdrm-dev_2.4.124-2_arm64.deb"
DRM_SHA256 = "7871c74757d8d000c900dbbdb0e81a2665893fcab1704b6019953529bb4c0f4a"
ZINK_HEADERS = (
    ("pool/main/libg/libglvnd/libglvnd-core-dev_1.7.0-1+b2_arm64.deb",
     "68452567d4c72c538b53b0092a1bd955dd4c5e6949b883e3024b3e65dbe88553"),
    ("pool/main/libz/libzstd/libzstd-dev_1.5.7+dfsg-1_arm64.deb",
     "05cf42de5c9fdf17f49f663b47bfe736f10fbc7080fcc3a86ac43d5d670de149"),
)
PYTHON_REQUIREMENTS = ("meson==1.8.5", "Mako==1.3.10", "PyYAML==6.0.3", "packaging==25.0")


def fingerprint():
    return hashlib.sha256(Path(__file__).read_bytes() + PATCH.read_bytes() + ZINK_PATCH.read_bytes() + HEADER.read_bytes()).hexdigest()


def verified_download(directory, item, expected):
    target = directory / Path(item).name
    incoming = target.with_suffix(target.suffix + ".part")
    if not target.exists():
        with urlopen("https://deb.debian.org/debian/" + item, timeout=120) as remote, incoming.open("wb") as local:
            shutil.copyfileobj(remote, local)
    downloaded = target if target.exists() else incoming
    if hashlib.sha256(downloaded.read_bytes()).hexdigest() != expected:
        raise ValueError(f"ARM64 Vulkan 建置來源校驗失敗 {downloaded.name}")
    if downloaded == incoming:
        incoming.replace(target)
    return target


def build(kit, libraries, *, zink=False):
    cache = kit / "panel-driver"
    cache.mkdir(exist_ok=True)
    compiler = shutil.which("zig")
    if not compiler:
        raise RuntimeError("需要 Zig 才能交叉編譯 Linux ARM64 圖形驅動")
    version = subprocess.check_output([compiler, "version"], text=True).strip()
    key = hashlib.sha256((fingerprint() + version + str(zink)).encode())
    dependencies = ["libdrm.so.2"]
    if zink:
        dependencies.append("libzstd.so.1")
    for name in dependencies:
        key.update((libraries / name).read_bytes())
    work = cache / key.hexdigest()
    work.mkdir(exist_ok=True)
    if zink:
        installed = work / "installed/usr"
        products = {"lib/libEGL_agenticos.so.0": installed / "lib/libEGL_agenticos.so.0",
                    "lib/libgallium-25.0.7.so": installed / "lib/libgallium-25.0.7.so",
                    "egl_apple.json": installed / "share/glvnd/egl_vendor.d/50_agenticos.json"}
    else:
        products = {"lib/libvulkan_virtio.so": work / "libvulkan_virtio.so"}
    ready = work / "ready"
    if ready.is_file() and all(path.is_file() and path.stat().st_size for path in products.values()):
        return products

    source = work / MESA
    if not source.exists():
        tar = verified_download(cache, MESA_URL, MESA_SHA256)
        subprocess.run(["bsdtar", "-xf", tar, "-C", work], check=True)
    changes = [PATCH]
    if zink:
        # 與隨附的 Debian EGL 供應者採用相同修訂，保留發行版的著色器修補。
        packaging = verified_download(cache, DEBIAN_MESA_URL, DEBIAN_MESA_SHA256)
        subprocess.run(["bsdtar", "-xf", packaging, "-C", work, "debian/patches"], check=True)
        patches = work / "debian/patches"
        series = (patches / "series").read_text().splitlines()
        changes = [patches / name for name in series if name and not name.startswith("#")] + [PATCH, ZINK_PATCH]
    for change in changes:
        patch = ["patch", "-f", "-p1", "-i", change]
        if subprocess.run([*patch, "-R", "-C"], cwd=source,
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode:
            subprocess.run(patch, cwd=source, check=True)
    shutil.copyfile(HEADER, source / "src/vulkan/wsi" / HEADER.name)

    sysroot = work / "sysroot"
    sysroot.mkdir(exist_ok=True)
    for url, expected in [(DRM_URL, DRM_SHA256), *(ZINK_HEADERS if zink else ())]:
        package = verified_download(cache, url, expected)
        data = subprocess.check_output(["ar", "p", package, "data.tar.xz"])
        subprocess.run(["bsdtar", "-xf", "-", "-C", sysroot], input=data, check=True)
    libdir = sysroot / "usr/lib/aarch64-linux-gnu"
    for name in dependencies:
        shutil.copyfile(libraries / name, libdir / name)
    if zink:
        # 開發套件的連結指向完整版本檔名，執行階段套件則以 SONAME 儲存。
        (libdir / "libzstd.so").unlink(missing_ok=True)
        (libdir / "libzstd.so").symlink_to("libzstd.so.1")

    venv = cache / "venv"
    python = venv / "bin/python3"
    if not python.is_file():
        subprocess.run([sys.executable, "-m", "venv", venv], check=True)
    python_ready = venv / "requirements"
    requirements = "\n".join(PYTHON_REQUIREMENTS)
    if not python_ready.is_file() or python_ready.read_text() != requirements:
        subprocess.run([python, "-m", "pip", "install", *PYTHON_REQUIREMENTS], check=True)
        python_ready.write_text(requirements)

    cross_file = work / "cross.ini"
    command = "'-target', 'aarch64-linux-gnu.2.38'"
    cross_file.write_text(f"""[binaries]
c = [{compiler!r}, 'cc', {command}]
cpp = [{compiler!r}, 'c++', {command}]
ar = [{compiler!r}, 'ar']
pkg-config = 'pkg-config'
[host_machine]
system = 'linux'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'
[properties]
needs_exe_wrapper = true
sys_root = {str(sysroot)!r}
pkg_config_libdir = [{str(sysroot / 'usr/lib/aarch64-linux-gnu/pkgconfig')!r}]
""")
    environment = dict(os.environ, PATH=str(venv / "bin") + os.pathsep + os.environ["PATH"])
    intermediate = work / "build"
    if zink:
        options = ["-Dvulkan-drivers=[]", "-Dgallium-drivers=zink", "-Degl=enabled",
                   "-Dglvnd=enabled", "-Dglvnd-vendor-name=agenticos", "-Dgbm=enabled",
                   "-Dgles1=enabled", "-Dgles2=enabled", "-Dopengl=true", "-Dzstd=enabled",
                   "-Dshader-cache=enabled", "-Dc_link_args=-Wl,--build-id=sha1 -Wl,-s",
                   "-Dcpp_link_args=-Wl,--build-id=sha1 -Wl,-s"]
    else:
        options = ["-Dvulkan-drivers=virtio", "-Dgallium-drivers=[]", "-Degl=disabled",
                   "-Dgbm=disabled", "-Dgles1=disabled", "-Dgles2=disabled", "-Dopengl=false",
                   "-Dzstd=disabled", "-Dshader-cache=disabled"]
    if not (intermediate / "build.ninja").is_file():
        subprocess.run([venv / "bin/meson", "setup", intermediate, source, "--cross-file", cross_file,
                        "--buildtype=release", "--wrap-mode=nofallback", "--prefix=/usr", "--libdir=lib",
                        "-Dplatforms=[]", "-Dglx=disabled", "-Dllvm=disabled", "-Dvalgrind=disabled",
                        "-Dlibunwind=disabled", "-Dzlib=disabled", "-Dxmlconfig=disabled",
                        "-Dbuild-tests=false", "-Dvideo-codecs=[]", *options], env=environment, check=True)
    ninja = ["ninja", "-C", intermediate, "-j", str(min(10, os.cpu_count() or 1))]
    if zink:
        subprocess.run(ninja, env=environment, check=True)
        subprocess.run([venv / "bin/meson", "install", "-C", intermediate, "--no-rebuild",
                        "--tags", "runtime", "--destdir", work / "installed"], env=environment, check=True)
    else:
        driver = Path("src/virtio/vulkan/libvulkan_virtio.so")
        subprocess.run([*ninja, driver], env=environment, check=True)
        shutil.copyfile(intermediate / driver, products["lib/libvulkan_virtio.so"])
    if not all(path.is_file() and path.stat().st_size for path in products.values()):
        raise RuntimeError("Mesa 驅動建置產物不完整")
    ready.touch()
    return products
