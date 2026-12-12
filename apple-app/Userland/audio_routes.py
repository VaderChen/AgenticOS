"""宿主音訊路由。裝置提供者回傳方向、持久識別碼與顯示名稱，未支援時沿用客體流程。"""

import errno
import hashlib
import json
import os
from pathlib import Path
import re
import tempfile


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

    def save(self, prefs):
        with tempfile.NamedTemporaryFile(dir=self.path.parent, delete=False) as tmp:
            temp = Path(tmp.name)
            try:
                tmp.write(json.dumps(prefs).encode())
                tmp.flush()
                os.fsync(tmp.fileno())
                os.replace(temp, self.path)
            finally:
                temp.unlink(missing_ok=True)

    def reply(self, args, config):
        routes = self.devices()
        if routes is None:
            return None
        prefs = self.preferences()
        mode = "off"
        if config.is_file():
            with config.open("rb") as source:
                header = source.readline(128).strip()
            if header in (b"# AgenticOS HRTF standard", b"# AgenticOS HRTF large"):
                mode = header.split()[-1].decode()
        if args:
            direction, key = args
            if direction not in routes or (key != "auto" and key not in routes[direction]):
                raise OSError(errno.ENODEV, "音訊裝置已離線")
            prefs[direction] = key
            self.save(prefs)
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
