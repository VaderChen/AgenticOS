"""以獨立資料目錄驗證本機行程查詢。"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def check(binary, root):
    def call(op, invalid=False, **fields):
        result = subprocess.run(
            [binary, "--calendar-ui" if op == "list" else "--calendar"],
            env=dict(os.environ, XDG_DATA_HOME=str(root), HOME=str(root)),
            input=json.dumps(dict(op=op, **fields)), capture_output=True, text=True,
        )
        if invalid:
            assert result.returncode != 0 and not result.stdout, result
            return
        assert result.returncode == 0, result.stderr
        return json.loads(result.stdout)["events"]

    rows = [
        ("2028-03-01", "09:00", "Review", 1),
        ("2028-02-29", "10:00", "Review 會議", 2),
        ("2028-02-28", "15:10", "其他", 3),
        ("2028-02-29", "", "假日", 0),
    ]
    for date, time, title, category in rows:
        call("save", event=dict(id="", date=date, time=time, title=title, category=category))
    file = root / "agenticos" / "calendar.json"
    before = file.read_bytes(), file.stat().st_mtime_ns
    assert [e["title"] for e in call("query")] == [rows[i][2] for i in (2, 3, 1, 0)]
    bounds = {"from": "2028-02-29", "to": "2028-02-29"}
    assert len(call("query", **bounds)) == 2
    assert len(call("query", **bounds, category=2, text=" REVIEW 會議 ")) == 1
    assert not call("query", **bounds, category=1)
    assert len(call("query", to="2028-02-28")) == 1
    assert len(call("query", **{"from": "2028-02-29"})) == 3
    for bad in [{"to": "2027-02-29"}, {"from": "2028-03-02", "to": "2028-03-01"},
                {"category": 4}, {"category": -1}, {"txt": "Review"}]:
        call("query", invalid=True, **bad)
    assert len(call("list")) == 4
    assert before == (file.read_bytes(), file.stat().st_mtime_ns)
    assert not call("query", same_start=True)
    call("save", event=dict(id="", date="2028-02-29", time="10:00", title="同步", category=0))
    assert len(call("query", same_start=True)) == 2
    assert len(call("query", same_start=True, category=2)) == 1
    print("日期邊界、閏日、排序、文字與分類篩選、錯誤處理、唯讀檢查通過")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        check(sys.argv[1], Path(directory))
