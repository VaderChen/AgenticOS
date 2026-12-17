"""用隔離快照驗證追蹤期限與停止條件。"""
import json
import select
import subprocess
import sys
import tempfile
import time
from contextlib import contextmanager
from pathlib import Path


def smoke(binary, root):
    key = "e9064908-467c-4c90-9b28-a7b2248feb71"
    plan = dict(id=key, thread="t", goal="匯整工時", language="zh-TW", state="running",
                steps=[dict(title="讀取", result=None), dict(title="合計", result=None)],
                rounds=1, idle=0, generation=1, note="", autorun=True)
    other = dict(plan, id="6b5c0a0c-5300-480a-b4d6-2dd017db1ae1", goal="另一個計畫")
    args = [binary, "--plan-status", "--data-dir", root, "--json"]

    def save():
        stage = root / "stage"
        stage.write_text(json.dumps({"Plans": [plan, other]}), encoding="utf8")
        stage.replace(root / "desktop.json")

    @contextmanager
    def watch(*flags, plain=False):
        options = args[:-1] if plain else args
        proc = subprocess.Popen([*options, "--watch", *flags], stdout=subprocess.PIPE,
                                stderr=subprocess.PIPE, bufsize=0)
        try:
            yield proc
        finally:
            if proc.poll() is None:
                proc.kill()
            proc.wait()

    def read(proc):
        assert select.select([proc.stdout], [], [], 4)[0], "未收到追蹤更新"
        line = proc.stdout.readline()
        assert line, proc.stderr.read()
        return json.loads(line)

    def finished(proc):
        assert proc.wait(timeout=3) == 0, proc.stderr.read()
        assert not proc.stdout.read()

    save()
    with watch(key, "--until", "step") as proc:
        assert read(proc)["steps_complete"] == 0
        other["state"] = "done"
        save()
        plan["rounds"] += 1
        save()
        assert read(proc)["rounds_used"] == 2
        plan["steps"][0]["result"] = "已讀取"
        save()
        assert read(proc)["steps_complete"] == 1
        finished(proc)

    first = dict(command="cli.current_identity",path="",output='{"exit_code":0}')
    second = dict(command="cli.system_load",path="",output='{"error":"本機工具原文"}')
    plan["inspection"] = dict(target="host_batch",calls=[
        dict(name="current_identity",arguments={}),dict(name="system_load",arguments={})])
    save()
    with watch(key,"--until","reading") as proc:
        baseline=read(proc)
        assert "new_readings" not in baseline
        assert [r["state"] for r in baseline["steps"][1]["batch"]]==["pending","pending"]
        plan["inspection"]["readings"]=[None,second]
        save()
        progress=read(proc)
        reference=progress["steps"][1]["batch"][1]["reference"]
        assert progress["new_readings"]==[reference] and "本機工具原文" not in str(progress)
        finished(proc)
    with watch(key,"--until","reading") as proc:
        assert "new_readings" not in read(proc)
        # 已有證據移到永久清單時不算新增，即使批次進度變了。
        del plan["inspection"]
        plan["steps"][1]["readings"]=[second]
        save()
        assert "new_readings" not in read(proc)
        plan["steps"][1]["readings"]=[second,second]
        save()
        assert "new_readings" not in read(proc)
        # 筆數沒變，但新內容必須能被追蹤器辨識。
        plan["steps"][1]["readings"]=[first,second]
        save()
        merged=read(proc)
        new,=merged["new_readings"]
        assert new!=reference and "batch" not in merged["steps"][1]
        finished(proc)
        for ref,state in [(new,"ok"),(reference,"failed")]:
            raw=subprocess.check_output([binary,"--plan-evidence",ref,"--data-dir",root])
            assert json.loads(raw)["state"]==state
    pending = plan["steps"][1]
    with watch(key, "--until", "failure", "--tool", "SYSTEM_LOAD") as proc:
        assert "new_readings" not in read(proc)
        # 忽略重送、不同工具的失敗、無法判斷的回覆與成功結果。
        pending["readings"].extend([second, dict(first, output='{"exit_code":3}'),
                                    dict(second, output="not-json"), dict(second, output='{"exit_code":0}')])
        save()
        assert "new_readings" not in read(proc)
        plan["inspection"] = dict(target="host_batch", calls=[dict(name="system_load", arguments={})],
                                  readings=[dict(second, output='{"exit_code":1}')])
        save()
        failed = read(proc)
        assert failed["new_readings"] == [failed["steps"][1]["batch"][0]["reference"]]
        finished(proc)
    with watch(key, "--tool", "cli.system_load", "--until", "success") as proc:
        assert "new_readings" not in read(proc)
        pending["readings"].extend(plan.pop("inspection")["readings"])
        pending["readings"].append(dict(first, output='{"exit_code":0,"value":3}'))
        save()
        assert "new_readings" not in read(proc)
        ok = dict(second, output='{"exit_code":0,"value":7}')
        pending["readings"].extend([ok, ok, dict(ok, output='{"exit_code":0,"value":8}')])
        save()
        successful = read(proc)
        assert len(set(successful["new_readings"])) == len(successful["new_readings"]) == 2
        finished(proc)
        for ref in successful["new_readings"]:
            raw = subprocess.check_output([binary, "--plan-evidence", ref, "--data-dir", root])
            evidence = json.loads(raw)
            assert evidence["state"] == "ok" and "system_load" in str(evidence)
    with watch(key, "--until", "reading", "--tool", "current_identity") as proc:
        assert "new_readings" not in read(proc)
        pending["readings"].append(dict(second, output='{"exit_code":5}'))
        save()
        assert "new_readings" not in read(proc)
        pending["readings"].append(dict(first, output='{"exit_code":2}'))
        save()
        assert len(read(proc)["new_readings"]) == 1
        finished(proc)
    # 舊的恢復紀錄不能觸發追蹤。不同路徑、參數與工具各自判定。
    previous = pending["readings"]
    success = dict(second, output='{"exit_code":0}')
    pending["readings"] = [second, success]
    save()
    with watch(key, "--until", "recovered", "--tool", "SYSTEM_LOAD", "--timeout", "5") as proc:
        assert "new_readings" not in read(proc)
        pending["readings"].extend([ok, dict(first, output='{"exit_code":7}'), first])
        save()
        assert "new_readings" not in read(proc)
        pending["readings"].extend([second, dict(success, path="/private"),
                                    dict(success, arguments={"name":"private"}),
                                    dict(second, output="unknown")])
        save()
        assert "new_readings" not in read(proc)
        # 同一次讀取看到失敗已恢復又失敗，等待真正的下一次恢復。
        pending["readings"].extend([success, second])
        save()
        assert "new_readings" not in read(proc)
        plan["inspection"] = dict(target="host_batch", calls=[dict(name="system_load", arguments={})],
                                  readings=[success])
        save()
        changed = read(proc)
        hit = changed["matched_step"]
        assert hit["failure_reference"] == reference and hit["step"] == 2
        assert changed["new_readings"] == [hit["reading_reference"]] == [changed["steps"][1]["batch"][0]["reference"]]
        assert "private" not in str(changed) and "本機工具原文" not in str(changed)
        finished(proc)
    with watch(key, "--until", "regressed", "--timeout", "5") as proc:
        assert "new_readings" not in read(proc)
        pending["readings"].extend(plan.pop("inspection")["readings"])
        save()
        assert "new_readings" not in read(proc)
        pending["readings"].extend([second, dict(first, output='{"exit_code":2}')])
        save()
        changed = read(proc)
        assert changed["matched_step"]["success_reference"] == hit["reading_reference"]
        assert changed["new_readings"][0] == reference and len(changed["new_readings"]) == 2
        finished(proc)
    # 下一步首次成功不能解除上一步的失敗。純文字模式須保留前後兩筆參照。
    plan["steps"].append(dict(title="驗收", result=None))
    save()
    with watch(key, "--until", "recovered", "--tool", "system_load", "--timeout", "5", plain=True) as proc:
        assert select.select([proc.stdout], [], [], 4)[0] and proc.stdout.readline()
        pending["result"] = "已合計"
        plan["steps"][2]["readings"] = [success]
        save()
        assert select.select([proc.stdout], [], [], 4)[0] and proc.stdout.readline()
        plan["steps"][2]["readings"].extend([second, success])
        save()
        snapshot = (root / "desktop.json").read_bytes()
        out, err = proc.communicate(timeout=3)
        assert proc.returncode == 0 and not err
        assert out.decode().splitlines()[-2:] == [
            "prior\t" + reference.replace(":2:", ":3:"),
            "reading\t" + hit["reading_reference"].replace(":2:", ":3:")]
        assert snapshot == (root / "desktop.json").read_bytes()
    plan["steps"].pop()
    pending["result"] = None
    pending["readings"] = previous
    save()
    with watch(key, "--until", "attention") as proc:
        assert read(proc)["next_action"] == "wait"
        plan["state"] = "paused"
        plan["questions"] = [dict(id="q", step=2, prompt="確認範圍", options=[])]
        save()
        assert read(proc)["next_action"] == "answer"
        finished(proc)
    with watch(key, "--until", "reading") as proc:
        assert read(proc)["state"] == "question"
        finished(proc)
    with watch(key, "--until", "step") as proc:
        assert read(proc)["state"] == "question"
        finished(proc)
    with watch("--state", "question", "--query", "合計", "--until", "match") as proc:
        assert read(proc)[0]["id"] == key
        finished(proc)
    del plan["questions"]
    plan["state"] = "running"
    save()
    with watch("--state", "attention", "--until", "match") as proc:
        assert read(proc) == []
        plan["state"] = "ready"
        save()
        assert read(proc)[0]["next_action"] == "start"
        finished(proc)

    plan["state"] = "running"
    pending = plan["steps"][1]
    pending["readings"] = [dict(command="cli.system_load", path="", output='{"exit_code":1}')]
    save()
    with watch("--state", "unresolved", "--until", "empty", "--timeout", "4") as proc:
        assert read(proc)[0]["matched_step"]["step"] == 2
        pending["readings"].append(dict(command="cli.system_load", path="", output='{"exit_code":0}'))
        save()
        assert read(proc) == []
        finished(proc)
    pending["readings"].pop()
    save()
    with watch("--state", "repeated", "--query", "tool:system_load", "--until", "match", "--timeout", "4") as proc:
        assert read(proc) == []
        pending["readings"].append(dict(command="cli.system_load", path="", output='{"exit_code":2}'))
        save()
        pair = read(proc)[0]["matched_step"]
        assert pair["failure_reference"] != pair["reading_reference"]
        finished(proc)
    with watch("--state", "recovered", "--until", "match", "--timeout", "4") as proc:
        assert read(proc) == []
        pending["readings"].append(dict(command="cli.system_load", path="", output='{"exit_code":0}'))
        save()
        pair = next(row["matched_step"] for row in read(proc) if row["id"] == key)
        assert pair["failure_reference"] != pair["reading_reference"]
        finished(proc)
    with watch("--state", "regressed", "--query", "tool:system_load", "--until", "match", "--timeout", "4") as proc:
        assert read(proc) == []
        pending["readings"].append(dict(command="cli.system_load", path="", output='{"exit_code":3}'))
        save()
        hit = next(row["matched_step"] for row in read(proc) if row["id"] == key)
        assert hit["success_reference"] == pair["reading_reference"]
        assert hit["failure_reference"] == hit["reading_reference"] != hit["success_reference"]
        finished(proc)
    del pending["readings"]
    plan["provider_retry"] = dict(attempts=1, at_ms=int(time.time()*1000)+700)
    save()
    before = (root / "desktop.json").read_bytes()
    with watch("--state", "retrying", "--until", "empty", "--timeout", "3") as proc:
        assert read(proc)[0]["id"] == key
        assert read(proc) == []
        finished(proc)
    assert before == (root / "desktop.json").read_bytes()

    start = time.monotonic()
    with watch(key, "--timeout", "1") as proc:
        assert read(proc)["retry_at_ms"] is None
        for i in range(8):
            other["rounds"] = i
            save()
            time.sleep(.1)
        assert proc.wait(timeout=2) != 0 and "逾時" in proc.stderr.read().decode()
        assert not proc.stdout.read()
        assert .95 <= time.monotonic()-start < 1.65
    with watch(key) as proc:
        assert read(proc)["state"] == "running"
        plan["state"] = "cancelled"
        save()
        assert read(proc)["state"] == "cancelled"
        finished(proc)
    for bad in [["--watch","--until","recovered"], [key,"--until","regressed"],
                ["--watch","--until","failure"], [key,"--until","success"],
                [key,"--watch","--tool","system_load"], [key,"--watch","--until","step","--tool","system_load"],
                [key,"--watch","--until","reading","--tool",""], [key,"--watch","--until","success","--tool","--json"],
                ["--watch","--until","reading"], [key,"--until","reading"], ["--timeout", "1"], [key, "--until", "step"], ["--watch", "--until", "attention"],
                [key, "--watch", "--until", "match"], ["--watch", "--until", "empty"],
                ["--watch", "--timeout", "0"], ["--watch", "--timeout", "86401"]]:
        result = subprocess.run([*args, *bad], capture_output=True, timeout=3)
        assert result.returncode != 0 and not result.stdout, bad
    print("計畫步驟、提問、指定工具成功與失敗、恢復與再次失敗、跨步驟隔離、篩選、重試到期、追蹤逾時與終止通過")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        smoke(sys.argv[1], Path(directory))
