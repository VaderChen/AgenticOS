"""用暫存的網卡與設定檔驗證安裝程式，測試不碰真實網路。"""
from pathlib import Path
import shutil
import subprocess
import tempfile

source = Path(__file__).resolve().parents[1] / "scripts/airdrop"
installer = (source / "install.sh").read_text()
block = installer[installer.index("    test -r mt7925-exclusive.toml"):installer.index("    apk add hostapd")]
assert "/sys/class/net/" in block and "/etc/owly" in block
block = block.replace("/sys/class/net/", "net/").replace("/etc/owly", "etc/owly")
with tempfile.TemporaryDirectory() as folder:
    root = Path(folder)
    template = root / "mt7925-exclusive.toml"
    shutil.copyfile(source / template.name, template)

    def profile(cards, success=True):
        shutil.rmtree(root / "net", ignore_errors=True)
        for i, (vendor, device) in enumerate(cards):
            path = root / "net" / str(i) / "device"
            path.mkdir(parents=True)
            (path / "vendor").write_text(vendor)
            (path / "device").write_text(device)
        result = subprocess.run(["sh", "-eu", "-c", block + '\ncat "$profile"'],
                                cwd=root, text=True, capture_output=True)
        assert (result.returncode == 0) == success, result
        return result.stdout

    amd = ("0x14c3", "0x0717")
    nv = ("0x14c3", "0x7925")
    profile([], False)
    profile([("0x0001", "0x0717"), ("0x14c3", "0x7927")], False)
    assert profile([nv]) == template.read_text()
    expected = template.read_text().replace("14c3:7925", "14c3:0717")
    assert profile([amd, amd]) == expected
    assert profile([amd, nv]) == expected + template.read_text()
    custom = root / "etc/owly/drivers.toml"
    custom.write_text(expected)
    assert profile([amd]) == expected
    profile([nv], False)
    assert custom.read_text() == expected
print("MT7925 雙型號、重複介面、未知網卡與自訂設定保護通過")
