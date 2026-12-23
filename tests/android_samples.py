"""離線測試共用的樣本驗證與 DEX 方法表讀取，與正式執行路徑分離。"""
import hashlib
from io import BytesIO
import json
import re
from struct import unpack_from
from zipfile import ZipFile


def references(data):
    # 獨立讀取 method_ids，包含 APK 內沒有實際走到的分支。
    def table(p):
        return unpack_from("<II", data, p)

    def string(i):
        start = unpack_from("<I", data, string_off + 4*i)[0]
        while data[start] & 128:
            start += 1
        return data[start+1:data.index(b"\0", start+1)].decode("utf8", "replace")

    _, string_off = table(56)
    n, off = table(64)
    types = [string(unpack_from("<I", data, off + i*4)[0]) for i in range(n)]
    _, proto_off = table(72)
    count, start = table(88)
    for i in range(count):
        owner, proto, name = unpack_from("<HHI", data, start + i*8)
        cls = types[owner]
        if not cls.startswith(("Ljava/", "Ljavax/", "Landroid/", "Lorg/json/", "Lorg/xml/sax/")):
            continue
        ret, params = table(proto_off + 12*proto + 4)
        args = ""
        if params:
            length = unpack_from("<I", data, params)[0]
            assert length <= 255
            args = "".join(types[i] for i in unpack_from(f"<{length}H", data, params+4))
        yield cls[1:-1], f"{string(name)}({args}){types[ret]}"


def read_apk(apk):
    for item in apk.namelist():
        if re.fullmatch(r"classes\d*\.dex", item):
            yield from references(apk.read(item))


def verify(path, digest):
    with path.open("rb") as f:
        h=hashlib.sha256()
        for data in iter(lambda: f.read(1024*1024), b""):
            h.update(data)
        if h.hexdigest() != digest:
            raise ValueError("樣本雜湊不符 " + path.name)


def collect(path, digest):
    verify(path, digest)
    with ZipFile(path) as archive:
        if path.suffix == ".apk":
            return set(read_apk(archive))
        combined = set()
        for part in json.loads(archive.read("manifest.json"))["split_apks"]:
            with ZipFile(BytesIO(archive.read(part["file"]))) as split:
                combined.update(read_apk(split))
        return combined
