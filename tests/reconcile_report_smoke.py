"""以單號逐筆比對，跨入口驗證同額不同筆、缺漏、負數、分頁、檔案與唯讀權限。"""
import json
import subprocess
import sys
import tempfile
from pathlib import Path

binary = sys.argv[1]
private = "PRIVATE_REF_321"


def encode(value):
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def call(*args, data=None, fail=False):
    run = subprocess.run([binary, *args], input=data, capture_output=True, text=True, timeout=20)
    assert bool(run.returncode) == fail, (args, run.returncode, run.stderr[:170])
    assert private not in run.stdout + run.stderr
    return run.stdout


source = dict(ledger='\ufeff"店,甲",+0.10\r\n"店,甲",0.20\r\n01,60\n01,40\n小計,-20\n沖銷,-10\n沖銷,10\nZ,33\nZ,-3',
              statement='"店,甲",0.3\n01,45\n01,55\n小計,-10\n1,-10\nZ,-3\n Z ,33')


def report(fail=False, **opts):
    out = call("--reconcile-report", "-", data=encode(dict(source, **opts)), fail=fail)
    if not fail:
        return json.loads(out)


lines = dict(ledger="X,8\n 01 ,1\n01,-2\n01,1\n01,1\n01,0",
             statement="01,1.00\nX,8\n01,+1\n01,-2\n01,5",reference="01")
detail = report(**lines)
assert detail["detail"] == dict(matched_pairs=3, ledger_unmatched=2, statement_unmatched=1,
    ledger_total="1.00",statement_total="5.00",difference="-4.00")
pairs = [(2,1,"1.00"),(3,4,"-2.00"),(4,3,"1.00"),(5,None,"1.00"),(6,None,"0.00"),(None,5,"5.00")]
assert detail["items"] == [dict(ledger_row=a,statement_row=b,amount=n) for a,b,n in pairs]
for key, subset in [("matched",detail["items"][:3]),("review",detail["items"][3:])]:
    page = report(**lines,filter=key,limit=2)
    assert page["detail"] == detail["detail"] and page["groups"] == 3
    assert page["items"]+report(**lines,filter=key,offset=page["next_offset"])["items"] == subset
assert report(reference="店,甲",filter="review")["groups"] == 3
assert report(reference="Z",filter="review")["groups"] == 0
assert report(reference="Z",filter="matched")["items"][0]["statement_row"] == 7
assert report(reference="x",ledger="",statement="x\t0",format="tsv")["items"][0]["ledger_row"] is None
end = report(reference="X",ledger="X,1\n"*4096,statement="X,-1\n"*4096,offset=8191)
assert end["groups"]==8192 and end["items"]==[dict(ledger_row=None,statement_row=4096,amount="-1.00")]
for opts in [dict(reference=private),dict(reference=" "),dict(reference="Z",filter="netted"),
             dict(reference="Z",offset=3),dict(reference="Z",limit=51),dict(reference="Z",ledger="Z,1\nX,no")]:
    report(fail=True,**opts)
full = report()
summary = full["summary"]
assert summary == dict(ledger_rows=9, statement_rows=7, references=6, review=5,
                       ledger_total="110.30", statement_total="110.30",
                       difference="0.00", absolute_difference="20.00",
                       counts=dict(matched=1, netted=2, mismatch=1, ledger_only=1, statement_only=1))
items = {item["reference"]: item for item in full["items"]}
assert items["Z"]["status"] == "matched" and items["01"]["status"] == "netted"
assert items["店,甲"]["ledger_count"] == 2 and items["店,甲"]["ledger"] == "0.30"
assert items["1"]["ledger"] is None and items["1"]["difference"] == "10.00"
assert items["沖銷"]["statement"] is None and items["沖銷"]["ledger"] == "0.00"
assert [r["reference"] for r in full["items"]] == ["1", "小計", "01", "店,甲", "沖銷", "Z"]
for state, count in {**summary["counts"], "review": 5}.items():
    group = report(filter=state)
    assert group["groups"] == count and group["summary"] == summary
    assert all((r["status"] != "matched" if state == "review" else r["status"] == state)
               for r in group["items"])
assert report(ledger="abc,0", statement="")["items"][0]["status"] == "ledger_only"
assert report(ledger="", statement="x\t-5", format="tsv")["summary"]["difference"] == "5.00"
assert report(ledger="x,-0.00", statement="x,+0")["summary"]["review"] == 0
assert report(ledger="x,999999999.99\n"*4000, statement="")["summary"]["ledger_total"] == "3999999999960.00"
assert report(ledger="x,0.01\n"*4096, statement="")["summary"]["ledger_total"] == "40.96"
checks = dict(ledger="\n".join(f"A{n:03},{n}" for n in range(103)), statement="")
paged = []
start = 0
while start is not None:
    v = report(**checks, offset=start, limit=50)
    paged.extend(row["reference"] for row in v["items"])
    start = v["next_offset"]
assert paged == [f"A{n:03}" for n in reversed(range(103))]
for text in [private, "x,0.001", "x,12.", "x,+ 4", "x,5,2", " ,1", '"x\ny",2', "x,1e3", "a"*129+",5",
             "x,0\n"*4097, "x,1234567890", "x"*65536, 'A,"1']:
    report(fail=True, ledger=text)
for opts in [dict(ledger="", statement=""), dict(limit=0), dict(limit=51), dict(offset=7), dict(filter="any"),
             dict(format="xlsx"), dict(statement="X,+-5"), dict(files=["a","b"])]:
    report(fail=True, **opts)
with tempfile.TemporaryDirectory() as folder:
    ledger, statement = (Path(folder)/f for f in ("帳本.csv", "對帳單.csv"))
    ledger.write_text(source["ledger"], encoding="utf8")
    statement.write_text(source["statement"], encoding="utf8")
    command = ["--reconcile-report", "--files", str(ledger), str(statement)]
    assert json.loads(call(*command)) == full
    assert json.loads(call(*command,"csv","review","1","--reference","01")) == report(reference="01",filter="review",offset=1)
    assert json.loads(call(*command, "csv", "review", "1")) == report(filter="review", offset=1)
    call("--reconcile-report", "--files", folder, str(statement), fail=True)
    ledger.write_text(private+"0"*65536, encoding="utf8")
    call(*command, fail=True)
print("對帳逐筆金額、同額不同明細、正負互抵、零元缺漏、檔案匯入與分頁通過")
args = dict(request=encode(source))
job = dict(name="reconcile_report", arguments=args)
assert "cli.reconcile_report" in call("--find-tools", "app:office.reconcile")
assert "cli.reconcile_report" in call("--find-tools", "雙表對帳")
assert json.loads(call("--local-tool", "reconcile_report", data=encode(args))) == full
prompt = call("--local-tool", "--run-prompt", "reconcile-review", "-", data=encode(args))
assert json.loads(prompt)["results"][0]["result"] == full
call("--local-tool", "reconcile_report", "--deny", "reconcile_report", data=encode(args), fail=True)
rpc = dict(method="tools/call", id=2, params=job, jsonrpc="2.0")
assert json.loads(call("--local-tool", "--analysis-request", data=encode(rpc)))["result"]["structuredContent"] == full
plan = dict(calls=[dict(job, expect=[dict(pointer="/summary/review", equals=5)])],
            outputs=dict(amount={"from": 0, "pointer": "/summary/absolute_difference"}),
            output_schema=dict(type="object", required=["amount"]))
assert json.loads(call("--local-tool", "--calculate-flow", data=encode(plan)))["result"] == dict(amount="20.00")
detail_job=dict(name="reconcile_report",arguments=dict(request=encode(lines)))
assert json.loads(call("--local-tool","reconcile_report",data=encode(detail_job["arguments"]))) == detail
for extra in [[], ["--defer-tools"]]:
    target = dict(name="agenticos.call", arguments=job) if extra else job
    messages = [dict(method="initialize", id=1, params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized"), dict(rpc, params=target),
                dict(method="agenticos/calculateFlow", id=3, params=plan),
                dict(method="prompts/list", id=4, params={})]
    messages.append(dict(rpc,id=5,params=dict(name="agenticos.call",arguments=detail_job) if extra else detail_job))
    replies = call("--mcp", "--allow", "reconcile_report", *extra,
                   data="".join(encode(dict(msg, jsonrpc="2.0"))+"\n" for msg in messages))
    data = {r["id"]: r["result"] for r in map(json.loads, replies.splitlines())}
    assert data[5]["structuredContent"] == detail
    assert data[2]["structuredContent"] == full
    assert data[3]["result"] == dict(amount="20.00")
    assert [p["name"] for p in data[4]["prompts"]] == ["reconcile-review"]
print("雙表對帳桌面、CLI、工作範本、一般與按需 MCP、純計算流程及權限通過")
