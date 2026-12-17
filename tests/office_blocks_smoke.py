"""在正式 Office 引擎比對 Word 分批閱讀及逐段樣式。"""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time


def office(action, *paths, reject=False, **body):
    proc = subprocess.run([sys.argv[1], "--office", action, *paths, "--stdin"],
                          input=json.dumps(body).encode(), capture_output=True, timeout=60)
    if reject:
        assert proc.returncode or "error" in json.loads(proc.stdout)
        return
    proc.check_returncode()
    doc = json.loads(proc.stdout)
    assert "error" not in doc, doc.get("error")
    return doc


with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / "段落.docx"
    office("save", "docx", path, append=[f"第 {n} 段 中文 ABC" for n in range(137)])
    original = path.read_bytes()
    revision = office("read", path)["revision"]
    options = dict(revision=revision)
    for start in (24, 120):
        begin = time.monotonic()
        first = office("read", path, **options, offset=start, prefetch_blocks=True)
        elapsed = time.monotonic() - begin
        extras = first.pop("block_batches")
        assert len(extras) == (3 if start == 24 else 0), len(extras)
        begin = time.monotonic()
        cursor = start
        for batch in [first, *extras]:
            expected = office("read", path, **options, offset=cursor)
            assert batch["offset"] == cursor
            for field in ("format", "revision", "name"):
                batch.setdefault(field, first[field])
            assert batch == expected
            cursor = expected["next_offset"]
        print("段落起點", start, "批數", 1+len(extras), "逐批與預讀秒數",
              round(time.monotonic()-begin, 3), round(elapsed, 3))
    for invalid in [dict(preview=True), dict(outline=True), dict(statistics=True)]:
        office("read", path, prefetch_blocks=True, reject=True, **invalid)
    office("update", path, revision=revision, prefetch_blocks=True, reject=True)
    assert original == path.read_bytes()
