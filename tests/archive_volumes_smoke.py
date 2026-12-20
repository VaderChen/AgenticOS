"""在無特權 Linux 帳號核對分卷預檢、還原、清單和失敗清理。"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import zipfile

binary = sys.argv[1]
assert os.getuid() != 0
mib = 1 << 20

def call(*args, ok=True, data=None):
    proc = subprocess.run([binary, *args], input=data, capture_output=True, text=True, timeout=30)
    assert (proc.returncode == 0) == ok, (args, proc.stdout, proc.stderr)
    return proc.stdout.rstrip("\n")

def files(*args, **kwargs):
    return call("--files", *args, **kwargs)

def rpc(name, arguments):
    messages = [
        dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params=dict(name=name, arguments=arguments)),
    ]
    data = "".join(json.dumps(dict(jsonrpc="2.0", **m))+"\n" for m in messages)
    reply = json.loads(call("--mcp", "--allow", name, data=data).splitlines()[-1])
    assert not reply["result"].get("isError"), reply
    return reply["result"]["structuredContent"]

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    paths = [root / name for name in ["原件 1", "二", "三", "四", "空白"]]
    for i, (path, size) in enumerate(zip(paths, [600000, 570000, 445000, 470000, 0])):
        path.write_bytes(bytes([i]) * size)
    for query, tool in [("app:utilities.archive 分卷預檢","host_archive_volume_plan"),
                        ("app:utilities.backup-volumes 分卷備份","host_archive_volumes")]:
        result = json.loads(call("--find-tools", query, "--json", "--limit", "1"))
        assert result["matches"][0]["tool"]["name"] == tool, result
    before = set(root.iterdir())
    args = dict(paths=json.dumps(list(map(str, paths))), mib="1")
    plan = json.loads(files("zip-volumes-plan", "1", *paths))
    assert plan == rpc("host_archive_volume_plan", args)
    assert plan["complete"] and plan["count"] == 2 and not plan["oversized"], plan
    assert before == set(root.iterdir())
    backup = Path(files("zip-volumes", "1", *paths))
    assert backup.parent == root and backup.stat().st_mode & 0o077 == 0
    second = rpc("host_archive_volumes", args)
    assert Path(second["directory"]) != backup
    assert rpc("host_verify_sha256_manifest", {"path":second["manifest"]})["verified"]
    seen = []
    dest = root / "還原"
    dest.mkdir()
    for part in plan["volumes"]:
        path = backup / part["name"]
        assert path.stat().st_size == part["bytes_upper_bound"] <= mib
        with zipfile.ZipFile(path) as z:
            assert z.testzip() is None
            assert z.namelist() == [paths[i].name for i in part["indices"]]
        info = json.loads(files("archive-test", path))
        assert info["checked_entries"] == len(part["indices"])
        unpacked = Path(files("archive-extract-to", path, info["revision"], "all", dest))
        for i in part["indices"]:
            assert (unpacked / paths[i].name).read_bytes() == paths[i].read_bytes()
            seen.append(i)
    assert sorted(seen) == list(range(len(paths)))
    manifest = backup / "SHA256SUMS"
    assert json.loads(files("verify-sha256-json", manifest))["matched"] == 2
    path.write_bytes(b"broken")
    assert json.loads(files("verify-sha256-json", manifest))["mismatched"] == 1
    path.unlink()
    assert json.loads(files("verify-sha256-json", manifest))["missing"] == 1

    limit = root / "邊界"
    limit.write_bytes(b"a" * (mib - 98 - 2*len(limit.name.encode())))
    exact = Path(files("zip-volumes", "1", limit))
    assert (exact / "Volume-001.zip").stat().st_size == mib
    with limit.open("ab") as stream:
        stream.write(b"b")
    assert json.loads(files("zip-volumes-plan", "1", paths[0], limit))["oversized"] == [1]
    link = root / "連結"
    link.symlink_to(paths[0])
    before = set(root.iterdir())
    for inputs in [[limit], [paths[0], limit], [link], [dest], [paths[0], paths[0]],
                   [paths[0], manifest], [], [root/"missing"]]:
        files("zip-volumes", "1", *inputs, ok=False)
    for val in ["0","-1","1.2","4294967296"]:
        files("zip-volumes", val, paths[0], ok=False)
    call("--local-tool", "host_archive_volumes", json.dumps(dict(mib="1",paths='["relative"]')), ok=False)
    assert before == set(root.iterdir())

    # 只預檢稀疏檔，確認大檔位移和上界不會截成 32 位元。
    sparse = root / "sparse"
    with sparse.open("wb") as stream:
        stream.truncate(4096*mib)
    assert not json.loads(files("zip-volumes-plan", "4096", sparse))["complete"]
    large = json.loads(files("zip-volumes-plan", "4097", sparse))
    assert large["complete"] and 4096*mib < large["volumes"][0]["bytes_upper_bound"] <= 4097*mib
    small = [root / f"test-{i}" for i in range(1025)]
    for f in small:
        f.touch()
    files("zip-volumes", "1", *small, ok=False)
    assert json.loads(files("zip-volumes-plan", "1", *small[:1024]))["complete"]
    too_many = dict(mib="1", paths=json.dumps(list(map(str, small[:65]))))
    call("--local-tool", "host_archive_volumes", json.dumps(too_many), ok=False)
    full = Path(files("zip-volumes", "1", *small[:64]))
    assert json.loads(files("archive-test", full / "Volume-001.zip"))["checked_entries"] == 64

    # 等待暫存檔出現後再更動來源，確認最後的版本核對涵蓋先寫完的成員。
    big = root / "變動"
    with big.open("wb") as stream:
        stream.truncate(32 * mib)
    before = set(root.iterdir())
    job = subprocess.Popen([binary, "--files", "zip-volumes", "64", big], stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE, text=True)
    deadline = time.monotonic()+10
    while job.poll() is None and time.monotonic()<deadline:
        if list(root.glob(".agenticos-volumes-*/set/Volume-001.zip")):
            with big.open("ab") as stream:
                stream.write(b"!")
            break
        time.sleep(.001)
    result=job.communicate(timeout=30)
    assert big.stat().st_size == 32*mib+1 and job.returncode != 0, result
    assert before == set(root.iterdir())
print("分卷預檢、實際 ZIP 大小、還原、MCP、SHA-256、來源變動與失敗清理通過")
