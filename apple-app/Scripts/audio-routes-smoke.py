"""檢查宿主音訊偏好、同名裝置、斷線回退與重新啟動。"""
from pathlib import Path
import errno
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
from audio_routes import AudioRoutes


def check(profile):
    config = profile / "spatial.conf"
    config.write_bytes(AudioRoutes.spatial_content("standard"))
    devices = [("input", "mic", "麥克風"), ("output", "one", "喇叭"),
               ("output", "two", "喇叭"), ("output", "three", "\t" + "裝置" * 60)]
    backend = AudioRoutes(profile, lambda: devices)
    rows = backend.reply([], config).decode().splitlines()
    assert rows[0] == "v2\tauto\tauto\tstandard"
    assert [r.split("\t")[0] for r in rows[1:]] == ["output"] * 3 + ["input"]
    assert all(len(r.split("\t")[2].encode()) <= 120 for r in rows[1:])
    key = rows[2].split("\t")[1]
    assert key != rows[1].split("\t")[1]
    backend.reply(["output", key], config)
    backend.reply(["input", rows[-1].split("\t")[1]], config)
    backend = AudioRoutes(profile, lambda: devices)
    modules = profile / "audio"
    modules.mkdir()
    config.unlink()
    for name in ("hrtf.so", "output.so"):
        (modules / name).touch()
    for mode in ("standard", "large", "off"):
        response = backend.reply(["spatial", mode], config, modules)
        assert response.splitlines()[0].split(b"\t")[1::2] == [key.encode(), mode.encode()]
        content = config.read_text()
        assert content.startswith(f"# AgenticOS HRTF {mode}\n")
        assert ('playback.pcm "agenticos_spatial_7_1"' in content) == (mode != "off")
        assert mode == "off" or f'label "{mode}"' in content
        backend = AudioRoutes(profile, lambda: devices)
        assert backend.reply([], config) == response
        assert backend.selected(False) == b"two" and backend.selected(True) == b"mic"
    (modules / "output.so").unlink()
    for mode in ("invalid", "standard"):
        try:
            backend.reply(["spatial", mode], config, modules)
        except OSError as error:
            assert error.errno in (errno.EINVAL, errno.ENOENT)
        else:
            raise AssertionError("應拒絕無效模式或缺少元件")
        assert config.read_text() == content
    config.write_text(content + "pcm.extra {}\n")
    assert backend.spatial_snapshot(config) is None
    try:
        backend.reply(["spatial", "off"], config, modules)
    except OSError as error:
        assert error.errno == errno.EINVAL
    else:
        raise AssertionError("不可覆寫非系統設定")
    config.write_text(content)
    removed = devices.pop(2)
    assert backend.selected(False) is None and backend.selected(True) == b"mic"
    try:
        backend.reply(["output", key], config)
    except OSError as error:
        assert error.errno == errno.ENODEV
    else:
        raise AssertionError("應拒絕已拔除的端點")
    devices.insert(0, removed)
    assert backend.selected(False) == b"two"
    backend.reply(["output", "auto"], config)
    assert backend.selected(False) is None and backend.selected(True) == b"mic"
    assert AudioRoutes(profile, lambda: None).reply([], config) is None


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        check(Path(tmp))
    print("宿主音訊路由測試通過")
