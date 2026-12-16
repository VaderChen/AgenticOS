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
        (root / "desktop.json").write_text(json.dumps({"Plans": [plan], "Language": "zh-TW"}), encoding="utf-8")
        raw = run("--plan-status", key, "--json")
        assert "成果內容" not in raw and checkpoint["progress"] not in raw
        steps = json.loads(raw)["steps"]
        assert steps == json.loads(run("--plan-evidence", key))["steps"]
        return steps

    def handoff():
        proc = subprocess.run([binary, "--plan-report", "--handoff", key, root],
                              text=True, capture_output=True, timeout=10, check=True)
        assert "成果內容" not in proc.stdout and "工具失敗內容" not in proc.stdout
        return proc.stdout

    steps = snapshot("running")
    brief = handoff()
    assert "等待執行結果" in brief and "[x] 1. 準備" in brief
    assert "[ ] 2. 讀取 · 目前步驟" in brief and "[ ] 3. 核對 GPU 負載" in brief
    assert checkpoint["progress"] in brief and checkpoint["next"] in brief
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
    assert not search("", "failures")
    def reading(output):
        return dict(command="cli.system_load", path="", output=output)

    failed = reading('{"exit_code":1,"stderr":"工具失敗內容"}')
    current = plan["steps"][1]
    current["readings"] = [reading(""), reading('{"exit_code":0}')]
    plan["inspection"] = dict(target="host_batch", calls=[
        dict(name="current_identity", arguments={}), dict(name="system_load", arguments={})
    ], readings=[None, failed])
    detail = snapshot("running")[1]
    assert detail["failures"]["count"] == 1 and detail["readings"] == 3
    ref = detail["failures"]["reference"]
    assert detail["batch"] == [
        dict(position=1, tool="current_identity", state="pending"),
        dict(position=2, tool="system_load", state="failed", reference=ref)]
    assert json.loads(run("--plan-evidence", key+":2"))["batch"] == detail["batch"]
    assert json.loads(run("--plan-evidence", ref))["state"] == "failed"
    assert "1. `current_identity` · 待回覆" in handoff()
    assert f"2. `system_load` · 失敗 · `{ref}`" in handoff()
    private = {"query":"參數不得外洩"}
    for output, state in [('{"exit_code":0,"stdout":"工具原文"}',"ok"), ("無法解析","unknown")]:
        plan["inspection"]["calls"][0]["arguments"] = private
        plan["inspection"]["readings"][0] = dict(command="cli.current_identity",path="",arguments=private,output=output)
        checked = snapshot("running")[1]
        assert checked["batch"][0]["state"] == state
        assert json.loads(run("--plan-evidence",checked["batch"][0]["reference"]))["state"] == state
        for report in [handoff(),json.dumps(checked,ensure_ascii=False)]:
            assert all(item not in report for item in ["工具原文","參數不得外洩","無法解析"])
    plan["inspection"]["readings"][0] = None
    assert not search("準備", "failures")
    assert search("tool:system_load", "unresolved")[0]["matched_step"]["failure_reference"] == ref
    assert not search("準備", "unresolved")
    assert not search("", "recovered")
    for query in ("", "整理", "讀取", key):
        hit, = search(query, "failures")
        assert hit["matched_step"]["failure_reference"] == ref
        assert hit["matched_step"]["step"] == 2
        assert "工具失敗內容" not in json.dumps(hit, ensure_ascii=False)
    del plan["inspection"]
    current["readings"].extend([failed, reading('{"error":"錯誤"}'), reading('{"exit_code":0}')])
    detail = snapshot("paused")[1]
    assert detail["failures"] == dict(count=2, reference=ref)
    assert f"`{ref}`" in handoff()
    assert f"`{key}:2`" in handoff()
    assert json.loads(run("--plan-evidence", ref))["number"] == 3
    assert not search("", "unresolved")
    for query in ("讀取", "整理", "tool:system_load"):
        recovered, = search(query, "recovered")
        pair = recovered["matched_step"]
        assert pair["step"] == 2 and pair["tool"] == "cli.system_load"
        assert json.loads(run("--plan-evidence", pair["failure_reference"]))["number"] == 4
        assert json.loads(run("--plan-evidence", pair["reading_reference"]))["state"] == "ok"
    assert not search("準備", "recovered")
    assert not search("tool:current_identity", "recovered")
    current["readings"].append(reading("未知"))
    snapshot("paused")
    assert search("", "recovered")[0]["matched_step"] == pair
    # 路徑或參數不同，以及結果無法解析，皆不應誤判已恢復。
    current["readings"].extend([failed, dict(reading('{"exit_code":0}'), path="/other"),
                                dict(reading('{"exit_code":0}'), arguments={"x":"a"}),
                                reading("未知")])
    snapshot("paused")
    assert search("tool:cli.system_load", "unresolved")[0]["matched_step"]["failure_reference"] == ref
    assert not search("tool:current_identity", "unresolved")
    assert not search("", "recovered")
    plan["steps"][0]["readings"] = [reading('{"exit_code":0}')]
    snapshot("paused")
    assert not search("", "recovered")
    del plan["steps"][0]["readings"]
    regression, = search("tool:system_load", "regressed")
    hit = regression["matched_step"]
    assert hit["success_reference"] == pair["reading_reference"]
    assert hit["reading_reference"] == hit["failure_reference"] == ref
    assert not search("準備", "regressed") and not search("tool:current_identity", "regressed")
    assert "工具失敗內容" not in json.dumps(regression, ensure_ascii=False)
    # 早期失敗已恢復，不能與之後的單次失敗配對。
    assert not search("", "repeated")
    current["readings"].extend([dict(failed, path="/other"), dict(failed, arguments={"x":"a"})])
    snapshot("paused")
    assert not search("", "repeated")
    current["readings"].extend([reading('{"exit_code":2}'), reading("未知")])
    snapshot("paused")
    repeated, = search("tool:system_load", "repeated")
    pair = repeated["matched_step"]
    assert pair["failure_reference"] == ref
    latest = search("", "regressed")[0]["matched_step"]
    assert latest["success_reference"] == hit["success_reference"]
    assert latest["reading_reference"] == pair["reading_reference"]
    assert json.loads(run("--plan-evidence", pair["reading_reference"]))["number"] == len(current["readings"]) - 1
    assert not search("準備", "repeated") and not search("tool:current_identity", "repeated")
    assert "工具失敗內容" not in json.dumps(repeated, ensure_ascii=False)
    current["readings"].append(reading('{"exit_code":0}'))
    snapshot("running")
    assert not search("", "repeated")
    # 其他參數的失敗仍存在，恢復主呼叫後應回到下一筆。
    other = search("", "regressed")[0]["matched_step"]
    assert other["success_reference"] != hit["success_reference"]
    current["readings"].extend([dict(reading('{"exit_code":0}'), path="/other"),
                                dict(reading('{"exit_code":0}'), arguments={"x":"a"})])
    snapshot("running")
    assert not search("", "regressed")
    del current["readings"][-3:]
    snapshot("cancelled")
    assert not search("", "repeated") and not search("", "regressed")
    assert not search("", "unresolved") and search("", "failures")
    current["result"] = "已結束"
    snapshot("running")
    assert not search("", "unresolved")
    assert not search("", "repeated") and not search("", "regressed")
    current["result"] = None
    del current["readings"]
    snapshot("running")
    run("--plan-evidence", ref, ok=False)
    assert not search("", "failures")
    token = steps[1]["checkpoint_reference"]
    assert checkpoint["progress"] in json.loads(run("--plan-evidence", token))["chunk"]
    checkpoint["progress"] = "更新後的進度"
    assert snapshot("running")[1]["checkpoint_reference"] != token
    run("--plan-evidence", token, ok=False)
    for state, current in [("ready", "pending"), ("paused", "paused"), ("cancelled", "cancelled")]:
        steps = snapshot(state)
        assert [s["status"] for s in steps] == [
            "completed", current, "cancelled" if state == "cancelled" else "pending"]
    def verify(state, action, group=None, minimum=None):
        snapshot(state)
        raw = json.loads(run("--plan-status", key, "--json"))
        assert raw["next_action"] == action and raw.get("minimum_round_limit") == minimum
        for name in ("resumable", "limited", "question"):
            assert len(search("GPU", name)) == int(name == group), (raw, name)
    verify("ready", "start")
    verify("running", "wait")
    verify("cancelled", "finished")
    assert "無需接續" in handoff() and "第二批資料" not in handoff()
    verify("paused", "resume", "resumable")
    plan["round_limit"] = 2
    verify("paused", "raise_limit", "limited", 3)
    assert "回合上限至少調高至 3" in handoff()
    plan["questions"] = [dict(id="q", step=2, prompt="保留原檔嗎？", options=["保留", "另存"])]
    verify("paused", "answer", "question")
    assert "保留原檔嗎？" in handoff() and "另存" in handoff() and "至少調高至" not in handoff()
    del plan["questions"]
    plan["rounds"] = plan["round_limit"] = 100
    verify("paused", "review_limit", "limited")
    plan["model_round_pending"] = True
    verify("paused", "resume", "resumable")
    for language, heading in [("en", "Plan handoff"), ("zh-TW", "計畫交接摘要"),
                              ("ja", "計画の引き継ぎ"), ("ko", "계획 인계 요약")]:
        (root / "desktop.json").write_text(json.dumps({"Plans": [plan], "Language": language}), encoding="utf-8")
        assert handoff().startswith("# " + heading + "\n")
    print("計畫清單、檢查點、四語交接摘要及接續條件測試通過")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        smoke(sys.argv[1], Path(directory))
