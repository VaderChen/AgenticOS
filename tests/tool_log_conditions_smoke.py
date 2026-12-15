"""從隔離桌面紀錄驗證正式 CLI 的條件、摘要與稽核範圍。"""
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory


def sample(index, number, text, thread="local", name="cpu_activity"):
    stdout = json.dumps({"usage": number, "error": {"message": text}})
    return dict(Thread=thread, Run="test", Call=f"sample-{index}", Name=name,
                Arguments="cli {}", Result=json.dumps(dict(stdout=stdout, exit_code=0)))


with TemporaryDirectory() as directory:
    data = dict(Current="local", Threads=[{"ID":"local"}, {"ID":"other"}], Observations=[
        sample(1, 79.5, "等待"),
        sample(2, 80, "GPU 等待逾時"),
        sample(3, "99", "正常"),
        sample(4, 95, "GPU 等待逾時", thread="other"),
        sample(5, 100, "GPU 等待逾時", name="vault_check"),
        sample(6, 92, "正常"),
    ])
    path = Path(directory) / "desktop.json"
    path.write_text(json.dumps(data))
    original = path.read_bytes()

    def query(pointer, condition, mode="--json"):
        command = [sys.argv[1], "--tool-log", "--data-dir", directory, "--source", "stdout",
                   "--pointer", pointer, "--where", condition, mode]
        return json.loads(subprocess.check_output(command, timeout=10))

    rows = query("/usage", ">=80")
    assert [r["field_match"]["value"] for r in rows["entries"]] == [92, 80], rows
    assert query("/usage", "<80", "--summary-json")["total"] == 1
    stats = query("/usage", ">=80", "--field-stats")
    assert stats == dict(count=2, non_numeric=0, min=80, max=92, newest=92, oldest=80, mean=86)
    assert query("/usage", ">100", "--field-stats") == dict(count=0, non_numeric=0, min=None,
        max=None, newest=None, oldest=None, mean=None)
    assert query("/usage", "!=80")["total"] == 2
    assert query("/error/message", '~"逾時"')["total"] == 1
    audit = query("/error/message", '~"逾時"', "--audit-json")
    assert audit["total"] == 1 and audit["filters"]["output_field"]
    assert "逾時" not in json.dumps(audit, ensure_ascii=False)
    base = [sys.argv[1], "--tool-log", "--data-dir", directory, "--source", "stdout",
            "--pointer", "/usage", "--field-stats"]
    stats = json.loads(subprocess.check_output(base))
    assert stats["count"] == 3 and stats["non_numeric"] == 1 and stats["oldest"] == 79.5
    assert "mean" not in query("/usage", ">=80", "--summary-json")
    for conflict in ["--audit-json", "--json", "--summary-json", "--watch"]:
        assert subprocess.run(base + [conflict], capture_output=True, timeout=5).returncode
    assert path.read_bytes() == original
    print("工具紀錄數值門檻、文字片段、型別、對話隔離與稽核通過")
