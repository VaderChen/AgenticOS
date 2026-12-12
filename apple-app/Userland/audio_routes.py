"""宿主音訊路由。裝置提供者回傳方向、持久識別碼與顯示名稱，未支援時沿用客體流程。"""

import errno
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import tempfile


SPATIAL_CONFIG = "/etc/alsa/conf.d/99-agenticos-spatial.conf"


class SpatialSnapshot(bytes):
    """只供客體讀取的固定模板快照，不變更宿主檔案權限。"""


class AudioRoutes:
    def __init__(self, profile, enumerate_devices):
        self.path = profile / "audio-routes.json"
        self.enumerate_devices = enumerate_devices

    def devices(self):
        rows = self.enumerate_devices()
        if rows is None:
            return None
        routes = {"output": {}, "input": {}}
        for direction, uid, label in rows:
            # 卡名需符合既有端點協定，不公開硬體 UID 或依賴列舉順序。
            key = "Host" + hashlib.sha256(uid.encode()).hexdigest()[:11] + ":0"
            name = " ".join(label.split()).encode()[:120].decode(errors="ignore")
            routes[direction][key] = (uid, name)
        return routes

    def preferences(self):
        try:
            data = json.loads(self.path.read_bytes())
        except (FileNotFoundError, ValueError):
            data = {}
        prefs = {"output": "auto", "input": "auto"}
        if isinstance(data, dict):
            for direction in prefs:
                key = data.get(direction)
                if isinstance(key, str) and re.fullmatch(r"Host[0-9a-f]{11}:0", key):
                    prefs[direction] = key
        return prefs

    @staticmethod
    def write_atomic(path, content):
        with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as tmp:
            temp = Path(tmp.name)
            try:
                tmp.write(content)
                tmp.flush()
                os.fsync(tmp.fileno())
                os.replace(temp, path)
            finally:
                temp.unlink(missing_ok=True)

    @staticmethod
    def spatial_content(mode):
        if mode not in ("off", "standard", "large"):
            raise OSError(errno.EINVAL, "未知的空間音訊設定")
        content = f"# AgenticOS HRTF {mode}\n"
        if mode != "off":
            # 與原生桌面共用同一份 ALSA 模板，客體仍使用原有的 7.1 濾波器。
            template = Path(__file__).with_name("spatial-alsa.conf")
            if not template.exists():
                template = Path(__file__).resolve().parents[2] / "linux/voice/spatial-alsa.conf"
            content += template.read_text(encoding="utf-8").replace("@PROFILE@", mode)
        return content.encode()

    @staticmethod
    def spatial_snapshot(config):
        # 僅完全符合內建模板的資料可作為系統設定。禁止跟隨連結或讀取裝置。
        try:
            fd = os.open(config, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
        except FileNotFoundError:
            return None
        with os.fdopen(fd, "rb") as source:
            if not stat.S_ISREG(os.fstat(fd).st_mode):
                raise OSError(errno.EINVAL, "空間音訊設定須為一般檔案")
            data = source.read(4097)
        for mode in ("off", "standard", "large"):
            if data.startswith(f"# AgenticOS HRTF {mode}\n".encode()) and data == AudioRoutes.spatial_content(mode):
                return SpatialSnapshot(data)
        return None

    @staticmethod
    def set_spatial(config, modules, mode):
        content = AudioRoutes.spatial_content(mode)
        if mode != "off" and (modules is None or not all(
                (modules / name).is_file() for name in ("hrtf.so", "output.so"))):
            raise OSError(errno.ENOENT, "缺少空間音訊元件")
        config.parent.mkdir(parents=True, exist_ok=True)
        AudioRoutes.write_atomic(config, content)

    def reply(self, args, config, modules=None):
        routes = self.devices()
        if routes is None:
            return None
        prefs = self.preferences()
        mode = "off"
        snapshot = self.spatial_snapshot(config)
        if snapshot is not None:
            mode = snapshot.split(b"\n", 1)[0].split()[-1].decode()
        elif config.exists() and args[:1] == ["spatial"]:
            raise OSError(errno.EINVAL, "無法辨識既有空間音訊設定")
        if args[:1] == ["spatial"]:
            mode = args[1]
            self.set_spatial(config, modules, mode)
        elif args:
            direction, key = args
            if direction not in routes or (key != "auto" and key not in routes[direction]):
                raise OSError(errno.ENODEV, "音訊裝置已離線")
            prefs[direction] = key
            self.write_atomic(self.path, json.dumps(prefs).encode())
        lines = ["v2\t{output}\t{input}\t".format(**prefs) + mode]
        for direction, devices in routes.items():
            lines.extend(f"{direction}\t{key}\t{name}" for key, (_, name) in devices.items())
        return ("\n".join(lines) + "\n").encode()

    def selected(self, capture):
        direction = "input" if capture else "output"
        key = self.preferences()[direction]
        if key != "auto":
            routes = self.devices()
            if routes and key in routes[direction]:
                return routes[direction][key][0].encode()
        # 暫時離線時跟隨系統，保留偏好供重新接上後使用。
        return None
