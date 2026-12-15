"""在桌面持有環境鎖、客體程式尚未執行時，初始化每套環境的識別與信任檔案。"""
import hashlib
import os
from pathlib import Path
import stat
import tempfile


def directory(parent, name):
    path = parent / name
    path.mkdir(exist_ok=True)
    if not stat.S_ISDIR(path.lstat().st_mode):
        raise OSError(f"客體目錄無效 {name}")
    return path


def read(path, limit):
    try:
        info = path.lstat()
    except FileNotFoundError:
        return b""
    if not stat.S_ISREG(info.st_mode) or info.st_size > limit:
        raise OSError(f"保留非標準客體檔案 {path.name}")
    return path.read_bytes()


def replace(path, data):
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as tmp:
        try:
            tmp.write(data)
            tmp.flush()
            os.chmod(tmp.name, 0o644)
            os.replace(tmp.name, path)
        finally:
            Path(tmp.name).unlink(missing_ok=True)


def prepare_guest(root, diagnostics, bundle=Path(__file__).with_name("guest-ca.pem")):
    try:
        etc = directory(root, "etc")
        identity = etc / "machine-id"
        if read(identity, 256).strip() in (b"", b"uninitialized", b"0" * 32):
            raw = bytearray(os.urandom(16))
            raw[6] = (raw[6] & 15) | 64
            raw[8] = (raw[8] & 63) | 128
            replace(identity, raw.hex().encode() + b"\n")
    except OSError as error:
        print(f"客體識別碼初始化略過 {error}", file=diagnostics)

    try:
        data = bundle.read_bytes()
        if not data.startswith(b"-----BEGIN CERTIFICATE-----") or not data.rstrip().endswith(b"-----END CERTIFICATE-----"):
            raise OSError("公開憑證格式無效")
        certs = directory(directory(directory(root, "etc"), "ssl"), "certs")
        target = certs / "ca-certificates.crt"
        marker = certs / ".agenticos-ca.sha256"
        previous = read(target, 4 << 20)
        managed = read(marker, 64)
        if previous != data:
            if previous and hashlib.sha256(previous).hexdigest().encode() != managed:
                return
            replace(target, data)
        digest = hashlib.sha256(data).hexdigest().encode()
        if managed != digest:
            replace(marker, digest)
    except OSError as error:
        print(f"客體公開憑證初始化略過 {error}", file=diagnostics)
