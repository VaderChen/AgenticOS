"""核對資料品質、收支、檔案容量、工作範本和工具測試台，僅使用合成資料及暫存目錄。"""
import json
import subprocess
import sys
import tempfile
from pathlib import Path

binary = sys.argv[1]
private = "私人備註_不應回傳"
policy = ["--allow", "cashflow_report,storage_report,table_profile"]
method = "agenticos/checkTools"


def run(*args, data=None, fail=False):
    raw = data if isinstance(data, str) else json.dumps(data, ensure_ascii=False)
    p = subprocess.run([binary, *args], input=raw, text=True, capture_output=True, timeout=20)
    assert bool(p.returncode) == fail, (args, p.returncode, p.stderr[:150])
    assert private not in p.stdout+p.stderr
    return p.stdout


def query(*args, **opts):
    return json.loads(run(*args, **opts))


def rpc(method, params, **opts):
    request = dict(jsonrpc="2.0", id=3, method=method, params=params)
    return query("--local-tool", "--analysis-request", *opts.get("flags", policy), data=request)["result"]


def call(name, request):
    return dict(name=name, arguments=dict(request=json.dumps(request, ensure_ascii=False)))


cash = dict(data='\ufeff2026-11-30,薪資,+100.10,'+private+'\r\n2026-12-01,"餐,飲",-0.01\n2026-12-02,薪資,-0.09')
storage = dict(data='9007199254740993\tA\\one.RS\n10\tB/two.rs\n20\tB/.env\n1\tplain.txt', format="tsv")
money = query("--cashflow", "-", data=cash)
files = query("--storage-report", json.dumps(storage))
assert money["summary"] == dict(count=3, net="100.00", expense="0.10", income="100.10")
assert money["items"][1]["name"] == "餐,飲"
selected = query("--cashflow", data=dict(cash, group="month", **{"from": "2026-12-01", "to": "2026-12-02"}))
assert selected["summary"]["net"] == "-0.10" and selected["items"][0]["name"] == "2026-12"
assert files["summary"] == dict(count=4, bytes="9007199254741024", largest_bytes="9007199254740993")
assert [r["name"] for r in files["items"]] == ["rs", "", "txt"]
sheet = dict(data="編號,日期,金額,備註\n001,2024-02-29,1.1,"+private+"\n001,2026-02-29,1e3,乙\n1, ,+0.2,丙",
             rules=[dict(column=1, required=True, unique=True),dict(column=2, required=True, kind="date"),
                    dict(column=3,kind="decimal")])
quality = query("--table-profile", "-", data=sheet)
assert quality["valid"] is False
assert quality["summary"] == dict(rows=3,columns=4,blank=1,duplicate=1,invalid_rows=2)
assert quality["items"][0]["distinct"] == 2
assert quality["items"][1]["first_rows"] == [2,3]
assert quality["items"][1]["wrong_type"] == 1
assert query("--table-profile",data=dict(sheet,limit=1))["summary"] == quality["summary"]
assert query("--table-profile",data=dict(sheet,rules=[]))["valid"] is None
detail_request = dict(sheet,view="issues")
details = query("--table-profile",data=detail_request)
assert details["summary"] == quality["summary"] and details["issue_count"] == 4
assert [(r["column"],r["row"],r["required_missing"],r["duplicate_of"],r["expected_kind"]) for r in details["items"]] == [
    (1,2,False,1,None),(2,2,False,None,"date"),(2,3,True,None,None),(3,2,False,None,"decimal")]
raw = dict(view="issues",header=False,data=('"'+private+'\nX",false\n')*16,
           rules=[dict(column=1,unique=True,kind="integer"),dict(column=2,kind="boolean")])
page2 = query("--table-profile",data=dict(raw,offset=12))
assert page2["issue_count"] == page2["summary"]["invalid_rows"] == 16
assert [r["row"] for r in page2["items"]] == [13,14,15,16]
assert all(r["duplicate_of"] == 1 and r["expected_kind"]=="integer" for r in page2["items"])
assert query("--table-profile",data=dict(raw,offset=16))["items"] == []
run("--table-profile",data=dict(raw,offset=17),fail=True)
run("--table-profile",data=dict(raw,view="other"),fail=True)
assert query("--table-profile",data=dict(sheet,view="columns")) == quality
assert query("--table-profile",data=dict(sheet,view="issues",rules=[]))["issue_count"] == 0
# 用含換行欄位核對資料列號。隱去欄名與儲存格後仍須保留總數、分頁與未設定規則狀態。
protected = dict(data='\ufeff'+private+',B\r\n"首列\n續文",0\r\n錯,1\r\n3,2\n4,2\n5,3\n6,假',
                 rules=[dict(column=1, kind="integer"), dict(column=2, unique=True, kind="integer")])
ranges = dict(protected, view="ranges", limit=2)
page = query("--table-profile", data=ranges)
assert page["items"] == [dict(first_row=1,last_row=2,rows=2),dict(first_row=4,last_row=4,rows=1)]
assert page["summary"]["invalid_rows"] == 4 and page["issue_count"] == 4 and page["range_count"] == 3
assert page["next_offset"] == 2 and page["offset"] == 0
last = query("--table-profile", data=dict(ranges,offset=2))
assert last["items"] == [dict(first_row=6,last_row=6,rows=1)] and last["next_offset"] is None
assert query("--table-profile", data=dict(ranges,offset=3))["items"] == []
run("--table-profile",data=dict(ranges,offset=4),fail=True)
minimal = dict(sheet,view="summary")
totals = query("--table-profile",data=minimal)
assert totals == dict(summary=quality["summary"], valid=False, issue_count=4, view="summary")
assert query("--table-profile",data=dict(ranges,rules=[]))["valid"] is None
assert query("--table-profile",data=dict(minimal,rules=[]))["valid"] is None
run("--table-profile",data=dict(minimal,offset=1),fail=True)
for req, exp in [(minimal,totals), (ranges,page)]:
    job = call("table_profile",req)
    assert query("--local-tool", "table_profile", data=job["arguments"]) == exp
    assert rpc("tools/call", job)["structuredContent"] == exp
    assert query("--local-tool","--run-prompt","table-quality","-",*policy,data=job["arguments"])["results"][0]["result"] == exp
with tempfile.TemporaryDirectory() as temp:
    rules_path = Path(temp)/"欄位規則.json"
    args = ("--table-profile","--policy",str(rules_path))
    for req, exp in [(minimal,totals), (ranges,page), (sheet,quality)]:
        rules_path.write_text(json.dumps({k:v for k,v in req.items() if k!="data"}))
        assert query(*args,data=req["data"]) == exp
    rules_path.write_text(json.dumps(dict(rules=[dict(column=1,unique=True)],view="ranges")))
    big = private+"\n"+("10001234\n"*24000)
    result = query(*args, data=big)
    assert result["summary"]["rows"] == 24000 and result["items"] == [dict(first_row=2,last_row=24000,rows=23999)]
    run(*args,data="A\n"+"A"*(256*1024),fail=True)
    for invalid in ['{"data":null}', '{"data":"不要匯入"}','{"rule":1}','{"view":"summary","view":"issues"}',' '*65537]:
        rules_path.write_text(invalid)
        run(*args, data="欄名\n1", fail=True)
    run("--table-profile","--policy",data="1",fail=True)
    run("--table-profile",data=dict(view="summary",data=None),fail=True)
    assert rpc("tools/call",call("table_profile",dict(policy=str(rules_path),data="x\n2")))["isError"]
print("欄名保護、問題列範圍、統計、24,000 列規則檔、工具與 Agent 範本通過")
for cmd, request, expected, name, prompt, app in [
        ("--table-profile", detail_request, details, "table_profile", "table-quality", "office.table-profile"),
        ("--table-profile", sheet, quality, "table_profile", "table-quality", "office.table-profile"),
        ("--cashflow", cash, money, "cashflow_report", "cashflow-review", "office.cashflow"),
        ("--storage-report", storage, files, "storage_report", "storage-review", "utilities.storage-report")]:
    page = query(cmd, data=dict(request, limit=1))
    assert page["items"] == expected["items"][:1] and page["next_offset"] == 1
    rest = query(cmd, data=dict(request, offset=page["next_offset"]))
    assert rest["items"] == expected["items"][1:] and rest["next_offset"] is None
    job = call(name, request)
    assert query("--local-tool", name, data=job["arguments"]) == expected
    assert rpc("tools/call", job)["structuredContent"] == expected
    assert rpc("tools/call", job, flags=["--deny", name])["isError"]
    result = query("--local-tool", "--run-prompt", prompt, "-", *policy, data=job["arguments"])
    assert result["results"][0]["result"] == expected
    assert "cli."+name in run("--find-tools", "app:"+app)
    for bad in [dict(limit=51), dict(format="xml"), dict(offset=999), dict(directory="/"), dict(data="")]:
        run(cmd, data=dict(request, **bad), fail=True)
for data in ["2026-02-29,A,1", "2026-01-01,A,0.001", "2026-03-03,A,1e5", "2026-02-01,,1"]:
    run("--cashflow", data=dict(data=data), fail=True)
for data in ["1,dir/", "1,dir/.", "-1,file", "1,x\n"*4097, "1,"+"a"*65536]:
    run("--storage-report", data=dict(data=data), fail=True)
assert query("--storage-report", data=dict(storage, group="folder"))["items"][0]["name"] == "A"
tree = dict(group="tree", data="10,src/a\n20,src/lib/x\n5,src\\lib\\x\n35,src\n9,src2/b\n3,/src/c\n4,./src/./lib/y")
top = query("--storage-report",data=tree)
assert [(i["name"],i["kind"],i["bytes"]) for i in top["items"]]==[
    ("src","folder","39"),("src","file","35"),("src2","folder","9"),("/","folder","3")]
assert top["summary"]==dict(count=7,bytes="86",largest_bytes="35")
child = dict(tree,scope="src")
detail = query("--storage-report",data=child)
assert detail["summary"]["count"]==4 and detail["summary"]["bytes"]=="39"
assert detail["items"][0]==dict(name="lib",kind="folder",bytes="29",largest_bytes="20",count=3)
leaf = query("--storage-report",data=dict(tree,scope="src\\lib"))
assert leaf["scope"]=="src/lib" and leaf["items"][0]["bytes"]=="25"
assert query("--storage-report",data=dict(tree,scope="/src"))["summary"]["bytes"]=="3"
assert query("--storage-report",data=dict(tree,group="file"))["items"][1]["name"]=="src/lib/x"
assert query("--local-tool","--run-prompt","storage-review","-",*policy,
             data=call("storage_report",child)["arguments"])["results"][0]["result"]==detail
for bad in [dict(group="folder",scope="src"),dict(scope="sr"),dict(scope="../src"),dict(data="1,a/../b")]:
    run("--storage-report",data=dict(tree,**bad),fail=True)
run("--cashflow",data=dict(cash,scope="src"),fail=True)
# 先按單檔大小過濾，再分組及分頁。目錄以外的檔案不計入排除量。
bounded = dict(child,size="5..10",limit=1)
filtered = query("--storage-report",data=bounded)
assert filtered["summary"] == dict(count=2,bytes="15",largest_bytes="10")
assert filtered["excluded"] == dict(count=2,bytes="24",largest_bytes="20")
assert filtered["groups"]==2 and filtered["next_offset"]==1
second = query("--storage-report",data=dict(bounded,offset=1))
assert second["summary"]==filtered["summary"] and second["excluded"]==filtered["excluded"]
assert second["items"][0]["name"]=="lib" and second["items"][0]["bytes"]=="5"
assert query("--local-tool","--run-prompt","storage-review","-",*policy,
             data=call("storage_report",bounded)["arguments"])["results"][0]["result"]==filtered
large = query("--storage-report",data=dict(storage,size=">9007199254740992"))
assert large["summary"]["bytes"]=="9007199254740993" and large["excluded"]["bytes"]=="31"
none = query("--storage-report",data=dict(storage,size="2KiB..1MiB"))
assert none["groups"]==0 and not none["items"] and none["summary"]["count"]==0 and none["excluded"]==files["summary"]
assert query("--storage-report",data=dict(data="0,a\n4,b",size="0"))["items"][0]["count"]==1
for bad in ["-1","1.5B","1.25kib..1kb","..","1MB..0","junk",1]:
    run("--storage-report", data=dict(storage,size=bad),fail=True)
run("--storage-report",data=dict(group="tree",data="1,../bad\n2,good",size="2"),fail=True)
run("--cashflow",data=dict(cash,size="0"),fail=True)
ranked = [(i%11,f"dir{i:03}/file") for i in reversed(range(353))]
request = dict(group="file",limit=31,data="\n".join(f"{n},{path}" for n,path in ranked))
pages=[]
while True:
    result=query("--storage-report",data=request)
    pages.extend(item["name"] for item in result["items"])
    if result["next_offset"] is None: break
    request["offset"]=result["next_offset"]
assert pages==[path for n,path in sorted(ranked,key=lambda pair:(-pair[0],pair[1]))]
# 前後兩側可能來自不同來源，資料夾名稱與同名檔案分開。零長度檔案也需辨識增減。
change = dict(group="tree", baseline_format="tsv", baseline="50\t舊/1\n5\t現\n0\t空白\n10\t相同/1\n10\t相同/2",
              data="2,現/a\n10,現/b\n30,新/1\n20,相同/1\n0,空白2")
diff = query("--storage-report",data=change)
summary = diff["summary"]
assert (summary["baseline_bytes"],summary["bytes"],summary["delta_bytes"],summary["max_abs_delta_bytes"]) == ("75","62","-13","50")
assert (summary["added_groups"],summary["removed_groups"],summary["changed_groups"]) == (3,3,1)
assert [(r["name"],r["kind"],r["delta_bytes"]) for r in diff["items"]][:4] == [
    ("舊","folder","-50"),("新","folder","30"),("現","folder","12"),("現","file","-5")]
assert [(r["name"],r["baseline_count"],r["count"]) for r in diff["items"][4:]] == [
    ("相同",2,1),("空白",1,0),("空白2",0,1)]
assert query("--storage-report",data=dict(change,scope="舊"))["summary"]["bytes"]=="0"
assert query("--storage-report",data=dict(change,scope="現"))["summary"]["delta_bytes"]=="12"
assert query("--storage-report",data=dict(change,size=">1MiB"))["groups"]==0
filt=query("--storage-report",data=dict(change,size=">=10"))
assert filt["summary"]["delta_bytes"]=="-10" and filt["excluded"]["bytes"]=="2" and filt["baseline_excluded"]["bytes"]=="5"
wide=query("--storage-report",data=dict(baseline="18446744073709551615,a\n18446744073709551615,a",data="1,a",group="file"))
assert wide["summary"]["delta_bytes"]==wide["items"][0]["delta_bytes"]=="-36893488147419103229"
for bad in [dict(baseline_format="tsv"),dict(baseline="../bad"),dict(baseline="1,../bad"),dict(baseline="1,a",baseline_format="xml"),
            dict(baseline={"directory":"/"}),dict(baseline=""),dict(baseline="1,a",offset=2**64-1)]:
    run("--storage-report",data=dict(data="2,a",group="tree",**bad),fail=True)
run("--cashflow",data=dict(cash,baseline="1,a"),fail=True)
job=call("storage_report",change)
assert rpc("tools/call",job)["structuredContent"]==diff
assert rpc("tools/call",job,flags=["--deny","storage_report"])["isError"]
assert query("--local-tool","--calculate-flow",*policy,data=dict(calls=[job]))["result"]==diff
assert query("--local-tool","--run-prompt","storage-review","-",*policy,data=job["arguments"])["results"][0]["result"]==diff
assert "storage_report" in run("--find-tools","比較容量變化")
# 混合新增、移除、同值與反向增減時逐頁核對，避免頁邊界的並列群組遺漏。
old={f'f{i}':(i*7)%13 for i in range(125) if i%5}
new={f'f{i}':(i*9)%13 for i in range(125) if i%4}
def rows(source):
    return '\n'.join(f"{v},{k}" for k,v in source.items())
wanted=sorted(set(old)|set(new),key=lambda name:(-abs(new.get(name,0)-old.get(name,0)),-int((name in old)!=(name in new)),name))
actual=[]
while len(actual)<len(wanted):
    part=query("--storage-report",data=dict(baseline=rows(old),data=rows(new),group="file",limit=7,offset=len(actual)))
    assert part["items"]
    assert part["summary"]["delta_bytes"]==str(sum(new.values())-sum(old.values()))
    actual.extend(row["name"] for row in part["items"])
assert actual==wanted
# 兩份清單各 4096 筆，名稱完全不重疊，須能走到合併後的第 8192 組。
def full_list(start):
    return '\n'.join(f"1,{v:03x}" for v in range(start,start+4096))
full=dict(baseline=full_list(0),data=full_list(4096),group="file",limit=5)
ordered=sorted(f"{v:03x}" for v in range(8192))
for offset in [0,4094,8187]:
    raw=json.dumps(dict(full,offset=offset),separators=(',',':'))
    large=query("--storage-report",data=raw)
    assert large==query("--local-tool","storage_report",data=dict(request=raw))
    assert large["summary"]["added_groups"]==large["summary"]["removed_groups"]==4096
    assert large["groups"]==8192 and large["summary"]["delta_bytes"]=="0"
    assert large["next_offset"]==(None if offset==8187 else offset+5)
    assert [item["name"] for item in large["items"]]==ordered[offset:offset+5]
print("容量基準、目錄增減、同名異型、空檔、分頁、超大整數、CLI、MCP 與工作範本通過")
with tempfile.TemporaryDirectory() as temp:
    root = Path(temp)
    (root/"src").mkdir()
    (root/"src"/"test.RS").write_bytes(b"abcd")
    (root/"name\\literal.rs").write_bytes(b"ef")
    (root/"loop").symlink_to(root, target_is_directory=True)
    scanned = query("--storage-report", "--directory", temp, "folder")
    assert scanned["skipped"] == 1 and scanned["summary"]["bytes"] == "6"
    assert [g["name"] for g in scanned["items"]] == ["src", "."]
    (root/"src"/"sub").mkdir()
    (root/"src"/"sub"/"more").write_bytes(b"123456")
    limited=query("--storage-report","--directory",temp,"tree","0","--size","4..5")
    assert limited["summary"]["bytes"]=="4" and limited["excluded"]["bytes"]=="8" and limited["skipped"]==1
    assert query("--storage-report","--directory",temp,"--size",">=6")["summary"]["bytes"]=="6"
    run("--storage-report","--directory",temp,"--size","1..0",fail=True)
    branch=query("--storage-report","--directory",temp,"tree")
    assert branch["skipped"]==1 and branch["items"][0]==dict(name="src",kind="folder",count=2,bytes="10",largest_bytes="6")
    assert branch["items"][1]["name"]=="name\\literal.rs"
    assert query("--storage-report","--directory",temp,"file")["items"][0]["name"]=="src/sub/more"
    run("--storage-report", "--directory", str(root/"loop"), fail=True)
    assert rpc("tools/call", call("storage_report", dict(directory=temp)))["isError"]
    assert not run("--storage-report","--inventory",temp,fail=True)
    folder=root/"清單"
    folder.mkdir()
    def snapshot(**opts):
        return run("--storage-report","--inventory",str(folder),**opts)
    assert not snapshot(fail=True)
    (folder/'a "b".txt').write_bytes(b"123")
    (folder/".hidden").mkdir()
    (folder/".hidden"/"x").write_bytes(b"12")
    (folder/"link").symlink_to(root)
    raw=snapshot()
    assert temp not in raw and "link" not in raw
    report=query("--storage-report",data=raw)
    direct=query("--storage-report","--directory",str(folder),"tree")
    assert report["items"]==direct["items"] and report["summary"]["bytes"]=="5"
    # 相同快照可來自 CLI 的現場目錄或 --inventory 輸出。禁止把快照中的路徑當成掃描目標。
    other = root/"新清單"
    other.mkdir()
    (other/"new.txt").write_bytes(b"1234567")
    (other/"link").symlink_to(root)
    current=query("--storage-report","--inventory",str(other))
    prev=query("--storage-report","--compare",str(folder),str(other))
    via_pipe=query("--storage-report","--compare","-",str(other),data=raw)
    assert prev.pop("baseline_skipped")==1 and via_pipe.pop("baseline_skipped") is None
    assert prev.pop("skipped")==via_pipe.pop("skipped")==1 and prev==via_pipe
    same=query("--storage-report",data=dict(current,baseline=json.loads(raw)["data"]))
    assert dict(prev,scope="")==same and same["summary"]["delta_bytes"]=="2"
    assert query("--storage-report","--compare",str(folder),str(other),"extension","0","--size",">=3")["summary"]["delta_bytes"]=="4"
    run("--storage-report","--compare",str(folder/"link"),str(other),fail=True)
    run("--storage-report","--compare",str(folder),str(other/"link"),fail=True)
    run("--storage-report","--compare","-",str(other),data={"directory":"/"},fail=True)
    run("--storage-report","--compare",str(folder),fail=True)
    (other/"new.txt").unlink()
    assert query("--storage-report","--compare",str(folder),str(other))["summary"]["delta_bytes"]=="-5"
    for i in range(4095):
        (folder/str(i)).touch()
    assert not snapshot(fail=True)
    for name in ["document_create", "calculate", "desktop.open_app"]:
        run("--local-tool", "--analysis-request", fail=True,
            data=dict(jsonrpc="2.0", id=2, method="tools/call", params=dict(name=name, arguments={})))
    run("--local-tool", "--analysis-request", fail=True, data=dict(jsonrpc="2.0", id=1, method="prompts/list"))

for fmt,data in [('records','[{"鍵":1},{"鍵":2}]'),('jsonl','{"鍵":1}\n{"鍵":2}'),
                 ('json','[["鍵"],["1"],["2"]]'),('csv','鍵\n1\n2'),('tsv','鍵\n1\n2')]:
    report = query("--table-profile",data=dict(data=data,format=fmt,rules=[dict(column=1,unique=True,kind="integer")]))
    assert report["valid"] and report["items"][0]["name"] == "鍵" and report["summary"]["rows"] == 2
for bad in [dict(format="json",data=json.dumps([private])),dict(rules=[dict(column=0,unique=True)]),dict(rules=[dict(column=2)]),
            dict(rules=[dict(column=1,unique=True)]*2),dict(rules=[dict(column=5,kind='date')]),
            dict(data="甲,乙\n1"),dict(format='jsonl',header=False),dict(data='x'*129+'\n0')]:
    run("--table-profile",data=dict(sheet,**bad),fail=True)
capped = query("--table-profile",data=dict(data='FAlse\n'+'1\n'*8,header=False,rules=[dict(column=1,kind='boolean')]))
assert capped['items'][0]['first_rows'] == [2,3,4,5,6] and capped['summary']['invalid_rows'] == 8
assert "desktop.calculate_flow" in run("--find-tools", "app:development.tool-check")
assert {p["name"] for p in query("--local-tool", "--prompts", *policy, "--deny", "storage_report")["prompts"]} == {"cashflow-review","table-quality"}
jobs = [dict(call("cashflow_report", cash), expect=[dict(pointer="/items", each="/count", gt=0),
        dict(pointer="/items", contains=money["items"][1]), dict(pointer="/items/1/name", contains="飲")]),
        dict(call("storage_report", storage), expect=[dict(pointer="/items", each="/bytes", type="string")])]
plan = dict(calls=jobs, check_values=True)
batch = ["--local-tool", "--check-batch", "--strict", *policy]
gate = dict(calls=[dict(call("table_profile",sheet),expect=[dict(pointer="/summary/invalid_rows",lte=0)])],check_values=True)
assert not query(*batch,data=gate,fail=True)["value_summary"]["all_valid"]
valid = query(*batch, data=plan)
assert valid == rpc(method, plan) and valid["value_summary"]["all_valid"] and not valid["dispatched"]
assert query("--local-tool", "--calculate-flow", *policy, data=dict(calls=jobs))["result"] == files
bad = dict(jobs[0], expect=[dict(pointer="/items", each="/count", gte=2),
           dict(pointer="/items", each="/name", contains=private), dict(pointer="/summary", each="", exists=True),
           dict(pointer="/items/0/name", contains=1), dict(pointer="/groups", contains=private)])
empty = call("cashflow_report", dict(cash, to="2026-01-01"))
incomplete = dict(calls=[bad, dict(empty, expect=jobs[0]["expect"][:1])], check_values=True)
report = query(*batch, data=incomplete, fail=True)
failures = report["results"][0]["value_check"]["failures"]
assert failures[0] == dict(index=0, item_index=1, reason="lower_bound_failed")
assert [v["reason"] for v in failures[1:]] == ["not_contained", "not_array", "type_mismatch", "not_searchable"]
assert report["results"][1]["value_check"]["failures"][0]["reason"] == "empty_array"
invalid = dict(jobs[0], expect=[dict(pointer="/items", each="xyz", type="number")])
assert query(*batch, data=dict(plan, calls=[invalid]), fail=True)["results"][0]["expect_issues"]["details"][0]["reason"] == "invalid_each"
malformed = dict(name="cashflow_report", arguments=dict(request='{"data":"'+private+'"'))
assert "request" in query(*batch, data=dict(calls=[malformed]), fail=True)["results"][0]["argument_issues"]["invalid_json"]
for extra in [[], ["--defer-tools"]]:
    job = call("storage_report", storage)
    target = dict(name="agenticos.call", arguments=job) if extra else job
    msgs = [dict(method="initialize", id=1, params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized"), dict(method=method, id=2, params=incomplete),
            dict(method="tools/call", id=3, params=target), dict(method="prompts/list", id=4, params={})]
    sized = call("storage_report",bounded)
    msgs.append(dict(method="tools/call",id=7,params=dict(name="agenticos.call", arguments=sized) if extra else sized))
    nested = call("storage_report",child)
    msgs.append(dict(method="tools/call",id=6,params=dict(name="agenticos.call", arguments=nested) if extra else nested))
    profile = call("table_profile", sheet)
    msgs.append(dict(method="tools/call",id=5,params=dict(name="agenticos.call", arguments=profile) if extra else profile))
    stream = "".join(json.dumps(dict(m, jsonrpc="2.0"))+"\n" for m in msgs)
    replies = {r["id"]: r["result"] for r in map(json.loads, run("--mcp", *policy, *extra, data=stream).splitlines())}
    cap = replies[1]["capabilities"]["experimental"][method]["expect"]
    assert "contains" in cap["operators"] and cap["each"]["requireNonEmpty"]
    assert replies[2] == report and replies[3]["structuredContent"] == files
    assert {p["name"] for p in replies[4]["prompts"]} == {"cashflow-review", "storage-review", "table-quality"}
    assert replies[5]["structuredContent"] == quality
    assert replies[6]["structuredContent"] == detail
    assert replies[7]["structuredContent"] == filtered
print("資料品質、收支、容量、唯讀範本、視窗權限、逐筆核對與一般和按需 MCP 一致性通過")
