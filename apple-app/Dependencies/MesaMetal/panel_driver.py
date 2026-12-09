"""交叉編譯具備 AgenticOS 直連顯示後端的 Linux ARM64 Mesa Venus。"""

import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
from urllib.request import urlopen


RECIPE = Path(__file__).resolve().parent
PATCH = RECIPE / "venus-panel.patch"
HEADER = RECIPE.parents[1] / "Guest" / "agenticos-fb-present.h"
MESA = "mesa-25.0.7"
MESA_URL = "pool/main/m/mesa/mesa_25.0.7.orig.tar.xz"
MESA_SHA256 = "592272df3cf01e85e7db300c449df5061092574d099da275d19e97ef0510f8a6"
DRM_URL = "pool/main/libd/libdrm/libdrm-dev_2.4.124-2_arm64.deb"
DRM_SHA256 = "7871c74757d8d000c900dbbdb0e81a2665893fcab1704b6019953529bb4c0f4a"
PYTHON_REQUIREMENTS = ("meson==1.8.5", "Mako==1.3.10", "PyYAML==6.0.3", "packaging==25.0")


def fingerprint():
    return hashlib.sha256(Path(__file__).read_bytes() + PATCH.read_bytes() + HEADER.read_bytes()).hexdigest()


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


def build(kit, libdrm):
    cache = kit / "panel-driver"
    cache.mkdir(exist_ok=True)
    compiler = shutil.which("zig")
    if not compiler:
        raise RuntimeError("需要 Zig 才能交叉編譯 Linux ARM64 Vulkan 驅動")
    version = subprocess.check_output([compiler, "version"], text=True).strip()
    key = hashlib.sha256((fingerprint() + version).encode() + libdrm.read_bytes()).hexdigest()
    work = cache / key
    work.mkdir(exist_ok=True)
    output = work / "libvulkan_virtio.so"
    if output.is_file() and output.stat().st_size:
        return output

    source = work / MESA
    if not source.exists():
        tar = verified_download(cache, MESA_URL, MESA_SHA256)
        subprocess.run(["bsdtar", "-xf", tar, "-C", work], check=True)
    patch = ["patch", "-f", "-p1", "-i", PATCH]
    if subprocess.run([*patch, "-R", "-C"], cwd=source,
                      stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode:
        subprocess.run(patch, cwd=source, check=True)
    shutil.copyfile(HEADER, source / "src/vulkan/wsi" / HEADER.name)

    sysroot = work / "sysroot"
    sysroot.mkdir(exist_ok=True)
    drm = verified_download(cache, DRM_URL, DRM_SHA256)
    data = subprocess.check_output(["ar", "p", drm, "data.tar.xz"])
    subprocess.run(["bsdtar", "-xf", "-", "-C", sysroot], input=data, check=True)
    shutil.copyfile(libdrm, sysroot / "usr/lib/aarch64-linux-gnu/libdrm.so.2")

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
    if not (intermediate / "build.ninja").is_file():
        subprocess.run([venv / "bin/meson", "setup", intermediate, source, "--cross-file", cross_file,
                        "--buildtype=release", "--wrap-mode=nofallback", "-Dvulkan-drivers=virtio",
                        "-Dgallium-drivers=[]", "-Dplatforms=[]", "-Dglx=disabled", "-Degl=disabled",
                        "-Dgbm=disabled", "-Dgles1=disabled", "-Dgles2=disabled", "-Dopengl=false",
                        "-Dllvm=disabled", "-Dvalgrind=disabled", "-Dlibunwind=disabled", "-Dzlib=disabled",
                        "-Dzstd=disabled", "-Dshader-cache=disabled", "-Dxmlconfig=disabled",
                        "-Dbuild-tests=false", "-Dvideo-codecs=[]"], env=environment, check=True)
    driver = Path("src/virtio/vulkan") / output.name
    subprocess.run(["ninja", "-C", intermediate, "-j", str(min(10, os.cpu_count() or 1)), driver],
                   env=environment, check=True)
    staging = output.with_suffix(".tmp")
    shutil.copyfile(intermediate / driver, staging)
    staging.replace(output)
    return output
