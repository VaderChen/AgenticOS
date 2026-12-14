"""跨平台驗證計畫快照、清單及檢查點參照。"""
import json
import subprocess
import sys
import tempfile
from pathlib import Path


def smoke(binary, root):
    def run(*args, ok=True):
        proc = subprocess.run([binary, *args, "--data-dir", root],
                              text=True, capture_output=True, timeout=10)
        assert (proc.returncode == 0) == ok, (args, proc.stderr, proc.stdout)
        return proc.stdout

    key = "e9064908-467c-4c90-9b28-a7b2248feb71"
    checkpoint = dict(progress="第一批資料", next="第二批資料")
    plan = dict(id=key, thread="t", goal="整理", language="zh-TW", state="running",
                steps=[dict(title="準備", result="成果內容"),
                       dict(title="讀取", result=None, checkpoint=checkpoint),
                       dict(title="核對 GPU\n負載", result=None)],
                rounds=2, idle=0, generation=1, note="", autorun=True)

    def snapshot(state):
        plan["state"] = state
        (root / "desktop.json").write_text(json.dumps({"Plans": [plan]}), encoding="utf-8")
        raw = run("--plan-status", key, "--json")
        assert "成果內容" not in raw and checkpoint["progress"] not in raw
        steps = json.loads(raw)["steps"]
        assert steps == json.loads(run("--plan-evidence", key))["steps"]
        return steps

    steps = snapshot("running")
    assert [s["status"] for s in steps] == ["completed", "in_progress", "pending"]
    assert "steps" not in json.loads(run("--plan-status", "--json"))[0]
    assert len(run("--plan-status", key).splitlines()) == 1
    assert len(run("--plan-status", key, "--steps").splitlines()) == 4
    def search(query, state="all"):
        return json.loads(run("--plan-status", "--query", query, "--state", state, "--json"))

    hit, = search("gpu  負載", "active")
    assert hit["goal"] == plan["goal"] and hit["current_step"] == "讀取"
    assert hit["matched_step"] == dict(step=3, title=plan["steps"][2]["title"], reference=key + ":3")
    assert "matched_step" not in search("整理")[0]
    assert search("GPU", "finished") == []
    assert not search("成果內容") and not search(checkpoint["progress"])
    assert run("--plan-status", "--query", "GPU").endswith("#3 · 核對 GPU 負載 — 整理\n")
    token = steps[1]["checkpoint_reference"]
    assert checkpoint["progress"] in json.loads(run("--plan-evidence", token))["chunk"]
    checkpoint["progress"] = "更新後的進度"
    assert snapshot("running")[1]["checkpoint_reference"] != token
    run("--plan-evidence", token, ok=False)
    for state, current in [("ready", "pending"), ("paused", "paused"), ("cancelled", "cancelled")]:
        steps = snapshot(state)
        assert [s["status"] for s in steps] == [
            "completed", current, "cancelled" if state == "cancelled" else "pending"]
    print("計畫清單與檢查點測試通過")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        smoke(sys.argv[1], Path(directory))
