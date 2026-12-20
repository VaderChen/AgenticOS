"""逐分鐘獨立核對跨日排班、人力缺口、重複班次及本機 Agent 入口。"""
from datetime import datetime, timedelta
from random import Random
import json
import subprocess
import sys

binary = sys.argv[1]
tool = "shift_plan"


def encode(value):
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def run(*args, data="", fail=False):
    proc = subprocess.run([binary, *args], input=data, capture_output=True, text=True, timeout=30)
    assert bool(proc.returncode) == fail, (args, proc.stderr[:200])
    if fail:
        assert not proc.stdout and "私人測試資料" not in proc.stderr
    return proc.stdout


def calculate(req):
    return json.loads(run("--shift-plan", "-", data=encode(req)))


base = datetime(2028, 2, 29, 22)


def moment(i):
    return (base + timedelta(minutes=i)).isoformat(timespec="minutes")


def roster(rows, minutes=480, minimum=2):
    return dict(start=moment(0), end=moment(minutes), minimum=minimum,
                rows="\n".join(f"{n}\t{moment(a)}\t{moment(b)}" if n else "" for n, a, b in rows))


def verify(rows, minutes, minimum, issues, limit):
    # 每分鐘掃過整張班表作為對照，與服務端的事件切段算法獨立。
    segments = []
    work = need = short = overlap = 0
    for i in range(minutes):
        active = {j:n.strip() for j,(n,a,b) in enumerate(rows,1) if n and a <= i < b}
        count = len(set(active.values()))
        missing = max(0, minimum - count)
        dup = [j for j,n in active.items() if list(active.values()).count(n) > 1]
        work += count
        need += missing
        short += int(missing > 0)
        overlap += int(bool(dup))
        if issues and not (missing or dup):
            continue
        if segments and segments[-1]["rows"] == list(active) and segments[-1]["end"] == moment(i):
            segments[-1]["end"] = moment(i+1)
            segments[-1]["minutes"] += 1
        else:
            segments.append(dict(start=moment(i),end=moment(i+1),minutes=1,present=count,
                                 missing=missing,rows=list(active),conflicts=dup))
    req = roster(rows, minutes, minimum)
    items = []
    while True:
        page = calculate(dict(req, issues_only=issues, offset=len(items), limit=limit))
        assert len(encode(page).encode())+37 <= 16384
        assert page["staffed_person_minutes"] == work and page["missing_person_minutes"] == need
        assert page["conflict_minutes"] == overlap and page["short_minutes"] == short
        assert page["groups"] == len(segments) and page["offset"] == len(items)
        assert page["shifts"] == sum(bool(n) for n,a,b in rows)
        assert page["included"] == sum(bool(n) and b > 0 and a < minutes for n,a,b in rows)
        assert len(page["items"]) <= page["page_size"] <= limit
        items.extend(page["items"])
        if page["next_offset"] is None:
            break
        assert page["items"] and page["next_offset"] == len(items)
    assert items == segments
    return page


rng = Random(934)
many = []
for _ in range(110):
    a = rng.randrange(-900,3100)
    many.append(("員工"+str(rng.randrange(24)),a,a+rng.randrange(1,750)))
for issues in [False, True]:
    verify(many,2880,10,issues,41)
    verify([(" 甲 ",-30,30),("",0,0),("乙",0,30),("甲",30,60),("甲",31,70),
            ("乙",60,75),("丙",75,77),("丁",-45,0)],75,2,issues,1)
    verify([],1,128,issues,50)
    verify([("甲",0,30),("甲",30,60)],60,1,issues,2)
dense = [("甲",i,300-i) for i in range(128)]
assert verify(dense,300,2,False,50)["page_size"] < 50
request = roster([("阿辰",0,240),("小林",0,120),("阿辰",180,300),("美玲",240,480),("文杰",300,480)])
expected = calculate(request)
assert expected["staffed_person_minutes"] == 840
assert expected["short_minutes"] == expected["missing_person_minutes"] == 120
assert expected["items"][2]["conflicts"] == [1,3]
assert calculate(dict(request,offset=5))["items"] == []
assert calculate(dict(request,rows=request["rows"].replace("T"," "))) == expected
assert json.loads(run("--shift-plan",encode(request))) == expected
assert calculate(roster([],31*1440,2))["missing_person_minutes"] == 31*2880
for extra in [dict(limit=0),dict(limit=51),dict(offset=6),dict(issues_only=1),dict(minimum=0),
              dict(minimum=129),dict(minimum=1.5),dict(start="0000-12-01T05:05"),
              dict(start="2027-02-29T22:00"),dict(end=moment(0)),dict(end=moment(44641)),
              dict(end="2028-03-01T06:01Z"),dict(end="2028-03-01T24:01"),
              dict(rows="私人測試資料"),dict(rows=" " * 65536),dict(私人測試資料=True),
              roster(dense+[("多",0,1)]),roster([("a"*49,0,10)]),roster([(" ",0,10)]),
              roster([("甲\t乙",0,10)]),roster([("甲",0,44641)]),roster([("甲",0,0)])]:
    run("--shift-plan",data=encode(dict(request,**extra)),fail=True)
for query in ["團隊排班表","Shift Planner","シフト管理","근무표","app:office.shift-plan"]:
    assert json.loads(run("--find-tools",query,"--json","--limit","1"))["matches"][0]["tool"]["name"] == tool, query
print("跨日、剪裁、交接、空班、逐分鐘對照、128 班重疊、分頁大小與輸入上限通過")
args = dict(request=encode(request))
call = dict(name=tool, arguments=args)
assert json.loads(run("--local-tool",tool,data=encode(args))) == expected
msg = dict(jsonrpc="2.0",id=3,method="tools/call",params=call)
for flag in ["--allow","--deny"]:
    result = json.loads(run("--local-tool","--analysis-request",flag,tool,data=encode(msg)))["result"]
    if flag == "--allow":
        assert result["structuredContent"] == expected
    else:
        assert result["isError"] and "structuredContent" not in result
for mode in [["--allow",tool], ["--allow",tool,"--defer-tools"], ["--desktop-agent"]]:
    params = dict(name="agenticos.call",arguments=call) if "--defer-tools" in mode else call
    wire = [dict(method="initialize",id=1,params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized"),dict(method="tools/list",id=2),
            dict(method="tools/call",id=3,params=params)]
    reply = run("--mcp",*mode,data="".join(encode(dict(jsonrpc="2.0",**m))+"\n" for m in wire))
    listing, report = [json.loads(line)["result"] for line in reply.splitlines()[-2:]]
    if mode == ["--allow",tool]:
        assert [t["name"] for t in listing["tools"]] == [tool]
    assert report["structuredContent"] == expected
flow = dict(calls=[call],outputs={"合計":{"from":0,"pointer":"/missing_person_minutes"}})
report = json.loads(run("--local-tool","--calculate-flow",data=encode(flow)))
assert report["result"] == {"合計":expected["missing_person_minutes"]}
print("四語系搜尋、桌面權限、CLI、MCP、延遲載入與工作流程通過")
