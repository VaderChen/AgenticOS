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
    def watch(*flags):
        proc = subprocess.Popen([*args, "--watch", *flags], stdout=subprocess.PIPE,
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
    for bad in [["--watch","--until","reading"], [key,"--until","reading"], ["--timeout", "1"], [key, "--until", "step"], ["--watch", "--until", "attention"],
                [key, "--watch", "--until", "match"], ["--watch", "--until", "empty"],
                ["--watch", "--timeout", "0"], ["--watch", "--timeout", "86401"]]:
        result = subprocess.run([*args, *bad], capture_output=True, timeout=3)
        assert result.returncode != 0 and not result.stdout, bad
    print("計畫步驟、提問、篩選、重試到期、追蹤逾時與終止通過")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        smoke(sys.argv[1], Path(directory))
