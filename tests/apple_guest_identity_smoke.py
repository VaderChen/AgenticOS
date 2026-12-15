"""以隔離的客體目錄驗證裝置識別與憑證更新。"""
import io
from pathlib import Path
import sys
import tempfile
from uuid import UUID

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "apple-app/Userland"))
from guest_identity import prepare_guest


def smoke(folder):
    a, b = folder / "a", folder / "b"
    bundle = folder / "guest-ca.pem"
    log = io.StringIO()
    for root in (a, b):
        root.mkdir()
    (b / "etc").mkdir()
    (b / "etc/machine-id").write_bytes(b"uninitialized\n")
    bundle.write_bytes(b"-----BEGIN CERTIFICATE-----\nYQ==\n-----END CERTIFICATE-----\n")
    for root in (a, b):
        prepare_guest(root, log, bundle)
    identity = a / "etc/machine-id"
    original = identity.read_text()
    assert UUID(hex=original.strip()).version == 4
    assert original != (b / "etc/machine-id").read_text()
    cert = a / "etc/ssl/certs/ca-certificates.crt"
    assert cert.read_bytes() == bundle.read_bytes()
    before = (identity.stat().st_ino, cert.stat().st_ino)
    prepare_guest(a, log, bundle)
    assert before == (identity.stat().st_ino, cert.stat().st_ino)
    custom = b / cert.relative_to(a)
    custom.write_bytes(b"custom")
    bundle.write_bytes(bundle.read_bytes().replace(b"YQ==", b"Yg=="))
    for root in (a, b):
        prepare_guest(root, log, bundle)
    assert cert.read_bytes() == bundle.read_bytes()
    assert custom.read_bytes() == b"custom"
    assert original == identity.read_text()
    assert not log.getvalue(), log.getvalue()

    outside = folder / "outside"
    outside.mkdir()
    linked = folder / "linked"
    linked.mkdir()
    (linked / "etc").symlink_to(outside)
    prepare_guest(linked, log, bundle)
    assert not list(outside.iterdir())
    assert log.getvalue()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        smoke(Path(tmp))
    print("客體識別與憑證測試通過")
