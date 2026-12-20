"""以隔離個人目錄驗證桌面、CLI 與 Agent 共用待辦清單。"""
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

binary = sys.argv[1]

def run(*args, data="", ok=True):
    proc = subprocess.run([binary, *args], env=env, input=data, capture_output=True,
                          timeout=20, text=True)
    assert (proc.returncode == 0) == ok, (args, proc.stderr, proc.stdout)
    return proc.stdout

def cli(op="task_query", ui=False, ok=True, **fields):
    raw = run("--tasks-ui" if ui else "--tasks", data=json.dumps(dict(op=op, **fields)), ok=ok)
    if ok:
        return json.loads(raw)

def rpc(name, fields, allow=None, fail=False):
    inputs = [
        dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params=dict(name=name, arguments=dict(request=json.dumps(fields)))),
    ]
    data = "".join(json.dumps(dict(jsonrpc="2.0", **i))+"\n" for i in inputs)
    reply = json.loads(run("--mcp", "--allow", allow or name, data=data).splitlines()[-1])
    if fail:
        assert "error" in reply or reply["result"]["isError"], reply
        return
    assert not reply["result"]["isError"], reply
    return reply["result"]["structuredContent"]

with tempfile.TemporaryDirectory() as temp:
    env = dict(os.environ, HOME=temp, XDG_DATA_HOME=temp)
    tools = {"task_query", "task_create", "task_update", "task_delete"}
    for label in ["office.tasks", "待辦事項", "Tasks", "タスク", "할 일"]:
        result = json.loads(run("--find-tools", "app:"+label, "--limit", "8", "--json"))
        assert tools <= {r["tool"]["name"] for r in result["matches"]}, result
    initial = rpc("task_query", {})
    assert initial["total"] == 0
    tasks = [dict(title="校閱文件", list="工作", note="Check\nDraft", due=initial["today"], important=True),
             dict(title="日用品", list="採買", due="2000-01-01")]
    fields = dict(revision=initial["revision"], tasks=tasks)
    rpc("task_create", fields, allow="task_query", fail=True)
    rpc("task_query", dict(op="task_create", **fields), fail=True)
    cli("calendar_query", ui=True, ok=False)
    for bad in [dict(title="  "), dict(title="A", due="2025-02-29"), dict(title="A", due="0000-01-01"),
                dict(title="A", id="x"), dict(title="x"*321), dict(title="x", list="x"*81)]:
        cli("task_create", tasks=tasks+[bad], revision=initial["revision"], ok=False)
    assert cli()==initial
    created = rpc("task_create", fields)
    assert len(set(created["created"])) == 2
    assert cli("task_create", **fields)["error"] == "tasks_changed"
    task = cli(view="today", ui=True)["tasks"][0]
    assert task["id"] == created["created"][0]
    assert cli(view="overdue")["tasks"][0]["title"]=="日用品"
    assert cli(view="important", text="DRAFT", list="工作")["tasks"]==[task]
    assert cli(list="")["total"]==0
    update = dict(id=task["id"],revision=created["revision"])
    cli("task_update", task={}, ok=False, **update)
    done = rpc("task_update", dict(task={"done":True}, **update))
    assert done["task"]["completed_at"] and done["task"]["note"]==task["note"]
    assert cli(view="done")["tasks"]==[done["task"]]
    assert cli()["counts"]==dict(open=1,overdue=1,important=0,today=0,done=1,all=2)
    reopened = cli("task_update", ui=True, id=task["id"], revision=done["revision"],
                   task=dict(done=False,due="",note="",list="",important=False))
    assert reopened["task"]["completed_at"] is None and cli(list="")["total"]==1
    bulk = cli("task_create", tasks=[dict(title=str(i)) for i in range(18)],revision=reopened["revision"])
    first = cli()
    assert first["total"]==20 and first["next_offset"]==8
    cli(offset=8, ok=False)
    anchored = cli(anchor_id=bulk["created"][-1])
    assert anchored["offset"]==16 and anchored["previous_offset"]==8
    assert anchored["tasks"][-1]["id"]==bulk["created"][-1]
    page = rpc("task_query", dict(offset=8,revision=first["revision"]))
    assert page["next_offset"]==16
    def write(i):
        return subprocess.run([binary,"--tasks"], env=env, text=True, capture_output=True,
            input=json.dumps(dict(op="task_create", revision=first["revision"], tasks=[dict(title=f"並行{i}")])) ,timeout=15)
    with ThreadPoolExecutor(max_workers=5) as pool:
        replies=list(pool.map(write, range(5)))
    assert sum(r.returncode==0 and "created" in json.loads(r.stdout) for r in replies)==1
    assert cli(offset=8,revision=first["revision"])["error"]=="tasks_changed"
    current = cli()
    assert current["total"]==21
    deleted = rpc("task_delete",dict(id=task["id"],revision=current["revision"]))
    assert deleted["deleted"]==task["id"] and cli()["total"]==20
    assert cli("task_delete", **update)["error"]=="tasks_changed"
    if sys.platform.startswith("linux"):
        def daily(*args):
            return run("--widget-daily", initial["today"], "", *args).splitlines()
        due_line="tasks\t1  日用品"
        assert due_line in daily("tasks") and due_line not in daily()
        changed=cli("task_update",revision=deleted["revision"],id=created["created"][1],task={"done":True})
        assert not any(s.startswith("tasks\t") for s in daily("tasks"))
        cli("task_create",revision=changed["revision"],tasks=[
            {"title":"晚點","due":initial["today"]},
            {"title":"重要","due":initial["today"],"important":True},
            {"title":"未來","due":"2099-01-01"}])
        assert "tasks\t2  重要" in daily("tasks")
    assert not (Path(temp)/"agenticos/calendar.json").exists()
    assert json.loads(run("--local-tool","task_query",json.dumps(dict(request="{}"))))==cli()
    batch=cli("task_create", revision=cli()["revision"], tasks=[
        dict(title=f"批次{i}", note=f"備註{i}", list="原清單", done=i==0) for i in range(24)])
    ids=batch["created"]
    params=dict(revision=batch["revision"], ids=ids, task=dict(done=True,important=True,list="新清單",due="2032-02-29"))
    path=Path(temp)/"agenticos/tasks.json"
    before=path.read_bytes()
    for bad in [dict(ids=[]),dict(ids=ids+[created["created"][1]]),dict(ids=[ids[0],ids[0]]),
                dict(ids=[ids[0],"missing"]),dict(id=ids[0]),dict(task={}),dict(task=dict(note="覆寫")),
                dict(task=dict(title="覆寫")),dict(task=dict(due="2031-02-29")),dict(task=dict(list="x"*81))]:
        cli("task_update",ok=False,**{**params,**bad})
        assert path.read_bytes()==before
    rpc("task_update",params,allow="task_query",fail=True)
    assert path.read_bytes()==before
    updated=rpc("task_update",params)
    assert updated["updated"]==ids and updated["revision"]!=batch["revision"]
    assert cli("task_update",ui=True,**params)["error"]=="tasks_changed"
    assert cli(view="done",list="新清單")["total"]==24 and cli(view="all",list="原清單")["total"]==0
    board=json.loads(path.read_bytes())
    original={item["id"]:item for item in json.loads(before)["items"]}
    for item in board["items"]:
        old=original[item["id"]]
        if item["id"] not in ids:
            assert item==old
            continue
        assert item["completed_at"] and item["important"] and item["due"]=="2032-02-29"
        assert item["title"]==old["title"] and item["note"]==old["note"]
        if old["completed_at"]:
            assert item["completed_at"]==old["completed_at"]
    reverse=ids[::-1]
    cleared=cli("task_update",ui=True,revision=updated["revision"],ids=reverse,
                task=dict(list="",due="",important=False,done=False))
    assert cleared["updated"]==reverse
    assert cli(view="open",text="批次",list="")["total"]==24
    assert all(not item["important"] and not item["due"] for item in json.loads(path.read_bytes())["items"] if item["id"] in ids)
    for term,expected in [("重複待辦","task_query"),("新增重複待辦","task_create"),("停止重複待辦","task_update"),
                          ("recurring tasks","task_query"),("create recurring task","task_create"),
                          ("繰り返しタスク","task_query"),("반복 할 일","task_query")]:
        match=json.loads(run("--find-tools",term,"--limit","1","--json"))["matches"][0]["tool"]
        assert match["name"]==expected,(term,match["name"])
    # 保留不含任何重複欄位的舊資料，並用各入口接續同一個版本。
    old=json.loads(path.read_bytes())["items"]
    assert not any("repeat" in t for t in old)
    revision=cli()["revision"]
    for invalid in [dict(repeat="daily"),dict(due="2096-01-31",repeat="sometimes"),
                    dict(due="2096-01-31",repeat="weekly",done=True),dict(anchor_day=31)]:
        cli("task_create",revision=revision,tasks=[dict(title="失敗",**invalid)],ok=False)
    series=rpc("task_create",dict(revision=revision,tasks=[
        dict(title="月底盤點",list="例行",note="複核",important=True,due="2096-01-31",repeat="monthly"),
        dict(title="工作日",list="例行",due="2096-01-31",repeat="weekdays")]))
    month,weekday=series["created"]
    repeating=cli(view="recurring",list="例行")
    assert repeating["recurring_count"]==repeating["total"]==2
    assert cli(view="recurring",text="複核")["total"]==1
    invalid_batch=dict(revision=series["revision"],ids=[ids[0],month],task=dict(done=True,due=""))
    untouched=path.read_bytes()
    cli("task_update",ok=False,**invalid_batch)
    assert path.read_bytes()==untouched
    fields=dict(revision=series["revision"],ids=[weekday,month],task=dict(done=True))
    finish=rpc("task_update",fields)
    assert cli("task_update",**fields)["error"]=="tasks_changed"
    follow={i["source_id"]:i for i in finish["scheduled"]}
    assert set(follow)=={month,weekday}
    assert follow[month]["due"]=="2096-02-29" and follow[weekday]["due"]=="2096-02-01"
    assert cli(view="done",list="例行")["total"]==2
    again=cli("task_update",revision=finish["revision"],id=month,task=dict(done=True))
    assert "scheduled" not in again and "repeat" not in again["task"]
    reopened=cli("task_update",revision=again["revision"],id=month,task=dict(done=False))
    checked=cli("task_update",revision=reopened["revision"],id=month,task=dict(done=True))
    assert "scheduled" not in checked and cli(view="recurring")["total"]==2
    item=cli(view="recurring",text="複核")["tasks"][0]
    assert item["id"]==follow[month]["id"] and item["important"] and item["anchor_day"]==31
    params=dict(revision=checked["revision"],id=item["id"],task=dict(done=True,due=item["due"],repeat="monthly"))
    march=json.loads(run("--local-tool","task_update",json.dumps(dict(request=json.dumps(params)))))
    successor,=march["scheduled"]
    assert successor["due"]=="2096-03-31"
    changed=cli("task_update",revision=march["revision"],id=successor["id"],task=dict(due="2096-03-15",done=True))
    assert changed["scheduled"][0]["due"]=="2096-04-15"
    stop=cli("task_update",revision=changed["revision"],ids=[follow[weekday]["id"],changed["scheduled"][0]["id"]],
             task=dict(repeat="none",due=""))
    assert not cli(view="recurring")["tasks"]
    assert json.loads(path.read_bytes())["items"][:len(old)]==old
    # 資料達上限或日期溢位時不得只留下已完成的一半。
    entry=dict(old[0],completed_at=None,due="9999-12-31",repeat="daily")
    path.write_text(json.dumps(dict(revision="boundary",items=[entry])))
    for n in [1,4096]:
        if n>1:
            entry["due"]="2096-02-28"
            path.write_text(json.dumps(dict(revision="boundary",items=[entry]+[dict(old[0],id=str(i)) for i in range(n-1)])))
        before=path.read_bytes()
        cli("task_update",revision="boundary",id=entry["id"],task=dict(done=True),ok=False)
        assert path.read_bytes()==before
print("重複待辦、四語工具搜尋、舊清單相容、月末、改期、重開、停用、原子更新及容量邊界通過")
print("待辦查詢、跨頁批次修改、原子寫入、版本衝突、併發、完成重開、刪除及 MCP 權限通過")
