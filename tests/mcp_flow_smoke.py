"""確認純計算流程的引用、條件、權限與 MCP 回覆。"""
import csv
import json
import subprocess
import sys

binary = sys.argv[1]
secret = "DO_NOT_ECHO"
opening = dict(name="board_variation", arguments=dict(record="go 9 B9 A9", moves="A8", step="2"))
replay = dict(name="board_replay", arguments=dict(record={"from": 0, "pointer": "/record"}),
              expect=[dict(pointer="/captures/black", equals=1)])
calc = dict(name="cli.calculate", arguments=dict(expression="137*2"))


def stats(pointer, index=0, **options):
    return dict(name="text_stats", arguments=dict(text={"from": index, "pointer": pointer, **options}))


def check(calls, error=None, flags=(), **params):
    out = subprocess.run([binary, "--local-tool", "--calculate-flow", *flags],
                         input=json.dumps(dict(calls=calls, **params)), capture_output=True, text=True, timeout=15)
    assert secret not in out.stdout + out.stderr
    assert (out.returncode == 0) == (error is None), out
    report = json.loads(out.stdout)
    assert not report["dispatched"] and report["ok"] == (error is None)
    if error:
        assert (report["failed_index"], report["error"]) == error and "result" not in report, report
    elif params.get("plan_only"):
        assert report["plan_only"] and report["completed"] == 0 and report["planned"] == len(calls)
        assert "result" not in report and "profile" not in report and "result_bytes" not in report
    else:
        assert report["completed"] == len(report["result_bytes"]) == len(calls)
    return report


plan = [opening, replay]
expected = check(plan)
assert expected["result"]["captures"]["black"] == 1
assert check([calc, stats("/result")])["result"]["characters"] == 3
assert check([opening, stats("/board", format="json"), stats("/moves")])["result"]["bytes"] == 1
selected = dict(opening, steps=[dict(op="select", pointer="/record")])
assert check([selected, stats("/text")])["result"]["bytes"] == len("go 9 B9 A9 A8")
check([calc], (0, "unavailable"), ["--allow", "calculate", "--deny", "calculate"])
check([opening, replay], (1, "unavailable"), ["--allow", "board_variation"])
check([dict(name="uuid_generate", arguments={})], (0, "not_calculable"))
for bad in [stats("", 1), stats("", 2), stats("bad"), stats("/board", format="html"), stats("/a"*33)]:
    check([opening, bad], (1, "invalid_reference"))
check([opening, stats("/missing")], (1, "missing_reference"))
check([opening, stats("/board")], (1, "reference_type"))
check([opening, dict(replay, expect=[dict(pointer="/next", equals=secret)]), stats("/missing")],
      (1, "expectation_failed"))
check([dict(name="text_stats", arguments=dict(text="a"*65536))], (0, "input_too_large"))
check([dict(name="text_stats", arguments=dict(text=secret*3000))], (0, "invalid_input"))

def field(index, pointer):
    return {"from": index, "pointer": pointer}


def table(value):
    request = dict(before="id,qty", after="id,qty\n01,"+value, keys=["id"])
    return dict(name="table_compare", arguments=dict(request=json.dumps(request)))


outputs = {"摘要": field(0, "/summary"), "分頁": field(0, "/next_offset"),
           "識別": field(0, "/changes/0/key"), "字數": field(1, "/characters")}
multi = [table("test"), stats("/changes/0/after/1")]
projected = check(multi, outputs=outputs)
assert projected["result"] == {"摘要": dict(added=1, changed=0, removed=0, unchanged=0),
                               "分頁": None, "識別": ["01"], "字數": 4}
assert check([selected], outputs={"完整": field(0, "")})["result"]["完整"]["text"] == "go 9 B9 A9 A8"
check(multi, (0, "missing_output"), outputs={"x": field(0, "/absent")})
check(multi, (1, "unavailable"), ["--allow", "table_compare"], outputs=outputs)
# 後續失敗不能回傳先前挑出的資料，錯誤也不能包含欄名或原始值。
check([table(secret), stats("/absent")], (1, "missing_reference"),
      outputs={secret:field(0, "/changes/0/after/1")})
for invalid in [None, [], {}, {" ":field(0,"")}, {"中"*22:field(0,"")},
                {"a":field(1,"")}, {"a":field(0,"/~2")}, {"a":field(0,"/x"*33)},
                {"a":dict(field(0,""), format="json")}, {str(i):field(0,"") for i in range(17)}]:
    bad = subprocess.run([binary,"--local-tool","--calculate-flow"],text=True,
                         input=json.dumps(dict(calls=[calc],outputs=invalid)),capture_output=True,timeout=10)
    assert bad.returncode and not bad.stdout, bad

# 複製同一路徑時，連同引號、跳脫字元及多位元組欄名計入輸出預算。
aliases = {'欄"'+str(i):field(0,"/changes/0/after/1") for i in range(16)}
def compact(value):
    return len(json.dumps(value,ensure_ascii=False,separators=(',',':')).encode())
room = 65536 - compact(dict.fromkeys(aliases,""))
width, extra = divmod(room, len(aliases))
first = next(iter(aliases))
aliases[first+'x'*extra] = aliases.pop(first)
assert compact(check([table("x"*width)], outputs=aliases)["result"]) == 65536
check([table("x"*(width+1))], (0,"output_too_large"), outputs=aliases)

# 由兩張不同格式的表格建立請求，只取回異動筆數。
left = dict(name="table_tools", arguments=dict(text="id\tqty\n01\t3", action="convert", **{"from":"tsv","to":"csv"}))
right = dict(name="table_tools", arguments=dict(text='[["id","qty"],["01","4"]]', action="convert", **{"from":"json","to":"csv"}))
compare = dict(name="table_compare", arguments=dict(request=dict(
    json=dict(before=None, after=None, keys=["id"]),
    bindings={"/before":field(0,"/text"), "/after":field(1,"/text")})))
joined = dict(calls=[left,right,compare], outputs={"changed":field(2,"/summary/changed")})
summary = check(**joined)
assert summary["result"] == {"changed":1}
check(joined["calls"], (2,"unavailable"), ["--deny","table_compare"])


# 兩份 300 列庫存只差一筆。核對送到客戶端的完整流程報告大小。
def stock(last):
    rows = ["id\tqty"] + [f"{i:04}\t{100 if i < 299 else last}" for i in range(300)]
    return dict(left, arguments=dict(left["arguments"], text="\n".join(rows)))


large = dict(joined, calls=[stock(100),stock(101),compare])
report = check(**large)
assert report["result"] == {"changed":1}
assert compact(report) < sum(report["result_bytes"]) // 10
print("300 列比對，步驟結果合計", sum(report["result_bytes"]), "位元組，流程報告", compact(report), "位元組")

# 轉換後也可直接使用欄位查詢和跨表查找。
lookup = dict(name="table_join", arguments={"from":"csv","to":"csv","text":field(0,"/text"),
              "lookup":"id,shop\n01,A","lookup_format":"csv","join":json.dumps(dict(mode="left",left=[1],right=[1]))})
group = dict(name="table_query", arguments={"from":"csv","to":"csv","text":field(1,"/text"),
             "query":json.dumps(dict(header=True,group_by=[3],sum=[2]))})
assert check([left,lookup,group])["result"]["text"] == "shop,count,sum_2\nA,1,3"
check([left,lookup,group], (1,"unavailable"), ["--deny","table_join"])


def inspect(template, bindings, **extra):
    return dict(name="json_pointer", arguments=dict(pointer="", text=dict(json=template, bindings=bindings, **extra)))


# 引用值即使看起來像另一個引用也不能再解析，陣列和 null 須保留型別。
source = '{"from":0,"pointer":"/absent"}'
quoted = dict(name="table_tools", arguments=dict(text=json.dumps([["id"],[source]]), action="convert",
                                                **{"from":"json","to":"tsv"}))
typed = inspect({"a/b~":[None]*5}, {"/a~1b~0/"+str(i):ref for i,ref in enumerate([
    field(0,"/changes/0/key"), field(0,"/summary"), field(0,"/next_offset"),
    field(0,"/summary/added"), field(1,"/text")])})
values = json.loads(check([table("xyz"),quoted,typed])["result"]["text"])["a/b~"]
assert values[:4]==[["01"],projected["result"]["摘要"],None,1] and list(csv.reader(values[4].splitlines())) == [["id"],[source]], values
ref = field(0,"/summary")
for bad in [inspect([None],{}), inspect(None,{"":ref}), inspect([None],{"/1":ref}),
            inspect([False],{"/0":ref}), inspect([None],{"/0":ref}, format="json"),
            inspect([None],{"/0":dict(ref, format="text")}), inspect([None],{"/0":field(1,"")}),
            inspect([None],{"/0":field(0,"/~3")}), inspect({"~":None},{"/~":ref}),
            inspect([None]*17,{"/"+str(i):ref for i in range(17)})]:
    check([table(secret),bad],(1,"invalid_reference"))
check([table(secret),inspect([None],{"/0":field(0,"/absent")})],(1,"missing_reference"))
check([table("x"*5000),inspect([None]*16,{"/"+str(i):field(0,"/changes/0/after/1") for i in range(16)})],
      (1,"input_too_large"))

# 每列按原順序取值，包含重複值和 null，保留巢狀陣列。
def changes(rows):
    request=dict(before="id,qty",after="id,qty"+rows,keys=["id"])
    return dict(name="table_compare",arguments=dict(request=json.dumps(request)))

batch_rows = changes("\n01,7\n02,3\n03,7")
ids = dict(field(0,"/changes"),each="/key/0")
qty = dict(ids,each="/after/1")
columns = dict(ids=ids,qty=qty,prior=dict(ids,each="/before"),keys=dict(ids,each="/key"))
values = dict(ids=["01","02","03"],qty=["7","3","7"],prior=[None]*3,keys=[["01"],["02"],["03"]])
assert check([batch_rows],outputs=columns)["result"]==values
assert check([changes("")],outputs=columns)["result"]=={k:[] for k in columns}
assert check([batch_rows],outputs={"rows":dict(ids,each="")})["result"]["rows"]==check([batch_rows])["result"]["changes"]
assert json.loads(check([batch_rows,inspect(dict.fromkeys(columns),{"/"+k:v for k,v in columns.items()})])["result"]["text"])==values
project_plan=dict(calls=[batch_rows,stats("/changes",each="/key/0",format="json")],
                  outputs=dict(ids=ids,bytes=field(1,"/bytes")))
project_report=check(**project_plan)
assert project_report["result"]==dict(ids=values["ids"],bytes=compact(values["ids"]))
check([batch_rows,stats("/changes",each="/key")],(1,"reference_type"))
check([batch_rows,stats("/summary",each="/key",format="json")],(1,"projection_type"))
check([batch_rows],(0,"projection_type"),outputs={"x":dict(ids,pointer="/summary")})
check([table(secret),stats("/changes",each="/missing",format="json")],(1,"missing_reference"))
check([table(secret)],(0,"missing_output"),outputs={"x":dict(ids,each="/missing")})
check([table(secret),inspect([None],{"/0":dict(ids,each="/missing")})],(1,"missing_reference"))
for bad in [None,True,{},1,"bad","/~9","/x"*33,"/"+"中"*86]:
    check([batch_rows,stats("/changes",each=bad,format="json")],(1,"invalid_reference"))
check([table("x"*5000)],(0,"output_too_large"),outputs={str(i):qty for i in range(16)})
check([table("x"*5000),inspect([None]*16,{"/"+str(i):qty for i in range(16)})],(1,"input_too_large"))
print("逐項取值、參數綁定、空陣列、型別、失敗保密及容量限制通過")

# 量測整頁明細與只回傳識別碼的報告，兩邊均包含流程中繼資料。
many=changes("".join(f"\n{i:03},{i*3}" for i in range(100)))
full=check([many])
brief=check([many],outputs={"ids":ids})
assert brief["result"]["ids"]==[r["key"][0] for r in full["result"]["changes"]]
assert len(brief["result"]["ids"])>=10 and compact(brief)<compact(full)//4
print(len(brief["result"]["ids"]),"筆異動只傳識別碼，報告位元組",compact(full),"降至",compact(brief))

# 每頁先取所需欄位，再把完整陣列提供給下一步。
def paged(source, spec, **opts):
    request=dict(json.loads(source["arguments"]["request"]),**opts)
    return dict(source,arguments=dict(request=json.dumps(request)),collect=spec)

collect=dict(pointer="/changes",each="/key/0",max_pages=4)
page_call=paged(many,collect,limit=25)
all_ids=[f"{i:03}" for i in range(100)]
page_plan=dict(calls=[page_call,stats("/items",format="json")],
               outputs=dict(ids=field(0,"/items"),pages=field(0,"/pages"),size=field(1,"/bytes")))
page_report=check(**page_plan)
assert page_report["result"]==dict(ids=all_ids,pages=4,size=compact(all_ids))
assert page_report["result_bytes"][0]==compact(dict(items=all_ids,pages=4,count=100,next_offset=None))
assert check([paged(many,collect,limit=25,offset=26)])["result"]==dict(
    items=all_ids[26:],pages=3,count=74,next_offset=None)
assert check([paged(changes(""),collect)])["result"]==dict(items=[],pages=1,count=0,next_offset=None)
assert check([paged(batch_rows,dict(collect,each="/before"),limit=1)])["result"]["items"]==[None]*3
assert check([paged(batch_rows,dict(pointer="/changes",max_pages=3),limit=1)])["result"]["items"]==check([batch_rows])["result"]["changes"]
# 全表摘要只交付一次，先讀取再移走明細，續頁必須一致。
shared=dict(collect,metadata={"摘要":"/summary","欄名":"/columns","總筆數":"/matched"})
shared_call=paged(many,shared,limit=25)
shared_plan=dict(calls=[shared_call,stats("/metadata/總筆數")],
    outputs={"摘要":field(0,"/metadata/摘要"),"欄名":field(0,"/metadata/欄名"),
             "全部":field(0,"/items"),"位數":field(1,"/characters")})
shared_report=check(**shared_plan)
assert shared_report["result"]=={"摘要":full["result"]["summary"],"欄名":["id","qty"],"全部":all_ids,"位數":3}
once=check([shared_call],profile=True)
assert once["profile"][0]["calls"]==4 and once["result_bytes"]==[compact(once["result"])]
assert check([paged(changes(""),shared)])["result"]["metadata"]["總筆數"]==0
assert check([paged(many,shared,limit=25,offset=26)])["result"]["metadata"]["總筆數"]==100
def meta_call(meta,source=batch_rows):
    return paged(source,dict(collect,metadata=meta),limit=1)
assert check([meta_call({"空":"/changes/0/before"})])["result"]["metadata"]=={"空":None}
assert check([meta_call({"鍵":"/changes/0/key/0"},changes("\n01,7"))])["result"]["metadata"]=={"鍵":"01"}
for bad in [None, [], {}, "/summary", ["/summary"], {" ":"/columns"}, {"x":"broken"},
            {"x":"/~9"}, {"x"*65:"/matched"}, {str(i):"/summary" for i in range(17)}]:
    check([meta_call(bad)],(0,"invalid_collect"))
check([meta_call({"a":"/missing"})],(0,"missing_reference"))
mismatch=meta_call({"鍵":"/changes/0/key/0"},changes("\n"+secret+",7\n02,3"))
failure=check([mismatch,stats("/count")],(0,"metadata_mismatch"),failure_context=True)
assert failure["stopped"]==dict(stage="collect",completed=0,page=2)
check([meta_call({str(i):"/changes" for i in range(16)},changes("\n01,"+"z"*5000))],(0,"result_too_large"))
print("分頁共用欄位、續頁驗證、保密與容量限制通過")
# 來源參數可由前一步的輸出組裝。
bound=dict(compare,collect=collect)
assert check([left,right,bound])["result"]["items"]==["01"]
check([page_call],(0,"unavailable"),["--deny","table_compare"])
check([paged(many,collect,limit=24),stats("/missing")],(0,"page_limit"))
check([dict(page_call,expect=[dict(pointer="/changes/0/key/0",equals="000")])],(0,"expectation_failed"))
check([dict(page_call,steps=[dict(op="sha256")])],(0,"invalid_collect"))
check([dict(page_call,collect=dict(collect,max_pages=16)),calc],(0,"call_limit"))
check([dict(page_call,collect=dict(collect,pointer="/summary"))],(0,"projection_type"))
check([paged(table(secret),dict(collect,each="/missing"))],(0,"missing_reference"))
check([dict(calc,collect=collect)],(0,"invalid_collect"))
for invalid in [None,{},dict(collect,max_pages=0),dict(collect,max_pages=17),dict(collect,each=None),
                dict(collect,pointer="bad"),dict(collect,request="x"),dict(collect,each="/~3")]:
    check([dict(page_call,collect=invalid)],(0,"invalid_collect"))
# 完整明細超過 64 KiB 時，只取鍵值依然能處理全部頁面。
big=changes("".join(f"\n{i:04},{i}" for i in range(1000)))
check([paged(big,dict(pointer="/changes",max_pages=10),limit=100)],(0,"result_too_large"))
short=check([paged(big,dict(collect,max_pages=10),limit=100)])
assert short["result"]["items"]==[f"{i:04}" for i in range(1000)]
print("10 頁共 1000 筆，識別碼流程報告",compact(short),"位元組")
# 排程固定每頁十六筆。日誌查詢由 request.limit 決定頁長。
schedule=dict(name="project_schedule",arguments=dict(request=json.dumps(dict(start="2026-12-18",
              rows="\n".join(f"T{i}\t項目{i}\t1" for i in range(33))))),
              collect=dict(pointer="/tasks",each="/id",max_pages=3))
assert check([schedule])["result"]["items"]==[f"T{i}" for i in range(33)]
log=dict(name="log_query",arguments=dict(request=json.dumps(dict(text="INFO a\nERROR b\nINFO c",limit=1))),
         collect=dict(pointer="/rows",each="/line",max_pages=3))
assert check([log])["result"]["items"]==[1,2,3]
print("跨頁表格、排程、日誌、引用、每頁條件及容量限制通過")

# 同一列可選多個具名欄位，保留數字、空值、巢狀物件與重複引用。
fields={"料號":"/key/0","數量":"/after/1","原值":"/before"}
records=[{"料號":i,"數量":q,"原值":None} for i,q in zip(values["ids"],values["qty"])]
ref=dict(ids,each=fields)
assert check([batch_rows],outputs={"明細":ref})["result"]=={"明細":records}
assert check([changes("")],outputs=dict(rows=ref))["result"]==dict(rows=[])
assert json.loads(check([batch_rows,inspect([None],{"/0":ref})])["result"]["text"])==[records]
assert check([batch_rows,stats("/changes",each=fields,format="json")])["result"]["bytes"]==compact(records)
assert check([log | {"collect":dict(log["collect"],each={"line":"/line","copy":"/line"})}])["result"]["items"]==[
    {"line":i,"copy":i} for i in range(1,4)]
named_plan=dict(calls=[paged(batch_rows,dict(collect,each=fields),limit=1),stats("/items",format="json")],
                outputs=dict(rows=field(0,"/items"),size=field(1,"/bytes")))
named_report=check(**named_plan)
assert named_report["result"]==dict(rows=records,size=compact(records))
nested=dict(ids,each={"row":"","id":"/key/0","same":"/key/0"})
assert check([batch_rows],outputs={"r":nested})["result"]["r"][0]==dict(
    row=check([batch_rows])["result"]["changes"][0],id="01",same="01")
pair=dict(id="/key/0",qty="/after/1")
pairs=check([paged(big,dict(collect,max_pages=10,each=pair),limit=100)])
assert pairs["result"]["items"]==[dict(id=f"{i:04}",qty=str(i)) for i in range(1000)]
print("10 頁共 1000 筆，識別碼與數量報告",compact(pairs),"位元組")
# 第二頁刪除列沒有 after/1，不能回傳第一頁資料。
mixed=dict(name="table_compare",arguments=dict(request=json.dumps(dict(
    before="id,qty\n01,2\n02,1",after="id,qty\n01,"+secret,keys=["id"]))))
check([paged(mixed,dict(collect,each=pair),limit=1)],(0,"missing_reference"))
check([mixed],(0,"missing_output"),outputs=dict(rows=dict(ids,each=pair)))
check([mixed,stats("/changes",each=pair,format="json")],(1,"missing_reference"))
for bad in [{"":""},{" ":""},{"中"*22:"/"},{"a\n":""},{"a":None},{"b":1},{"x":"/~2"},
            {"z":"/x"*33},{str(i):"" for i in range(17)}]:
    check([batch_rows,stats("/changes",each=bad,format="json")],(1,"invalid_reference"))
    check([paged(batch_rows,dict(collect,each=bad))],(0,"invalid_collect"))
# 精算轉義後的欄名、陣列與物件開銷。剛好 64 KiB 成功，多一位元組即拒絕。
paths={'欄"'+str(i):"/after/1" for i in range(16)}
room=65536-compact(dict(r=[dict.fromkeys(paths,"")]))
width,extra=divmod(room,16)
if extra:
    paths[next(iter(paths))+"x"*extra]=paths.pop(next(iter(paths)))
rows=dict(r=dict(ids,each=paths))
assert compact(check([table("x"*width)],outputs=rows)["result"])==65536
check([table("x"*(width+1))],(0,"output_too_large"),outputs=rows)
check([table("x"*5000),stats("/changes",each=paths,format="json")],(1,"input_too_large"))
check([paged(table("x"*5000),dict(collect,each=paths))],(0,"result_too_large"))
print("具名多欄取值、跨頁一致性與容量邊界通過")

# 陣列投影按請求順序排列，跨頁保留空值與重複欄位，不重複傳輸欄名。
columns=["/after/1","/key/0","/before","/key/0"]
matrix=[[v["數量"],v["料號"],None,v["料號"]] for v in records]
ordered=dict(ids,each=columns)
assert check([batch_rows],outputs=dict(r=ordered))["result"]["r"]==matrix
assert check([changes("")],outputs=dict(r=ordered))["result"]["r"]==[]
assert json.loads(check([batch_rows,inspect([None],{"/0":ordered})])["result"]["text"])==[matrix]
assert check([batch_rows,stats("/changes",each=columns,format="json")])["result"]["bytes"]==compact(matrix)
assert check([batch_rows],outputs=dict(r=dict(ids,each=[""])))["result"]["r"]==[
    [row] for row in check([batch_rows])["result"]["changes"]]
matrix_plan=dict(calls=[paged(batch_rows,dict(collect,each=columns),limit=1),stats("/items",format="json")],
                 outputs=dict(rows=field(0,"/items"),size=field(1,"/bytes")))
matrix_report=check(**matrix_plan)
assert matrix_report["result"]==dict(rows=matrix,size=compact(matrix))
narrow=["/key/0","/after/1"]
arrays=check([paged(big,dict(collect,max_pages=10,each=narrow),limit=100)])
assert arrays["result"]["items"]==[[row["id"],row["qty"]] for row in pairs["result"]["items"]]
assert compact(arrays)<compact(pairs)
print(f"1000 列兩欄完整報告由 {compact(pairs)} 降至 {compact(arrays)} 位元組")
check([paged(mixed,dict(collect,each=narrow),limit=1)],(0,"missing_reference"))
check([mixed],(0,"missing_output"),outputs={"r":dict(ids,each=narrow)})
for bad in [[],[1],["bad"],[None],["/~3"],[""]*17,["/a"*33],["/"+"中"*86]]:
    check([batch_rows,stats("/changes",each=bad,format="json")],(1,"invalid_reference"))
    check([paged(batch_rows,dict(collect,each=bad))],(0,"invalid_collect"))
repeated=["/after/1"]*16
check([table("x"*5000),stats("/changes",each=repeated,format="json")],(1,"input_too_large"))
check([paged(table("x"*5000),dict(collect,each=repeated))],(0,"result_too_large"))
room=65536-compact(dict(r=[[""]*16]))
width,extra=divmod(room,16)
output={"r"+"x"*extra:dict(ids,each=repeated)}
assert compact(check([table("x"*width)],outputs=output)["result"])==65536
check([table("x"*(width+1))],(0,"output_too_large"),outputs=output)
print("二維陣列順序、跨頁、型別、保密及容量邊界通過")

# 最終規格驗證的是選欄後的報告。失敗時不能輸出前面步驟擷取的值。
schema = dict(type="object", required=["字數"], properties={"字數":dict(type="integer",minimum=1)})
assert check(multi, outputs=outputs, output_schema=schema) == projected
assert check(plan, output_schema=dict(required=["captures"])) == expected
check([dict(opening,expect=[dict(pointer="",schema=False)]),replay],(0,"expectation_failed"))
blocked = dict(calls=multi,outputs=outputs,output_schema=dict(required=[secret]))
denied = check(**blocked, error=(1,"output_schema_mismatch"))
assert "result_bytes" not in denied
# 預檢只驗證時限。真正執行時，所有列和續頁共用同一份時限。
for bad in (False, None, "10", 0, -1, 1.5, 600001):
    p = subprocess.run([binary, "--local-tool", "--plan-flow"], timeout=15, text=True,
                       input=json.dumps(dict(calls=[calc], timeout_ms=bad)), capture_output=True)
    assert p.returncode and "timeout_ms" in p.stderr and not p.stdout, p
assert check([calc], timeout_ms=600000)["timeout_ms"] == 600000
assert check([calc], plan_only=True, timeout_ms=1)["timeout_ms"] == 1
assert "timeout_ms" not in expected
# 不假設主機速度或在哪一頁停止。先確認同一份請求在寬鬆時限內能完整執行。
large = changes("".join(f"\n{i:04},7" for i in range(800)))
timed = dict(calls=[paged(large, dict(collect, max_pages=8), limit=100)],
             batch=dict(pointer="/rows",id="/id"), inputs=dict(rows=[{"id":secret},{"id":"B"},{"id":"C"}]),
             row_indices=[2,0], timeout_ms=1, failure_context=True, continue_on_error=True, profile=True)
p = subprocess.run([binary,"--local-tool","--calculate-flow"], input=json.dumps(dict(timed,timeout_ms=60000)),
                   capture_output=True,timeout=15,text=True,check=True)
normal = json.loads(p.stdout)
assert normal["ok"] and normal["profile"][0]["calls"] == 16 and normal["batch"]["completed"] == 2
def timeout_report(report):
    assert report["error"] == "flow_timeout" and report["timeout_ms"] == 1, report.keys()
    assert not report["ok"] and not report["dispatched"] and report["failed_index"] == 0
    assert report["failed_row"] in (0, 2) and report["batch"]["completed"] < 2
    assert report["batch"]["row_indices"] == [0, 2] and report["batch"]["phase"] in ("preflight","execute")
    assert "stage" in report["stopped"] and "completed" in report["stopped"]
    assert not {"result","profile","result_bytes","diagnostic","plan"}.intersection(report)
    assert secret not in json.dumps(report)
timeout_report(check(error=(0,"flow_timeout"), **timed))
print("整批時限、選列、續頁、預檢、超時不交付部分結果通過")
method = "agenticos/calculateFlow"
msgs = [dict(method="initialize", id=1, params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"),
        dict(method=method, id=2, params=dict(calls=plan, _meta=dict(progressToken="go")))]
msgs.extend([dict(method=method,id=3,params=dict(calls=multi,outputs=outputs)),
             dict(method=method,id=4,params=dict(calls=multi,outputs={"bad":field(2,"")}))])
msgs.extend([dict(method=method,id=6,params=project_plan),
             dict(method=method,id=7,params=dict(calls=[batch_rows],outputs={"x":dict(ids,each=None)}))])
msgs.append(dict(method=method,id=8,params=page_plan))
msgs.append(dict(method=method,id=14,params=shared_plan))
msgs.append(dict(method=method,id=15,params=dict(calls=[mismatch,stats("/count")],failure_context=True)))
msgs.append(dict(method=method,id=10,params=matrix_plan))
msgs.append(dict(method=method,id=9,params=named_plan))
msgs.append(dict(method=method,id=11,params=blocked))
msgs.append(dict(method=method,id=12,params=dict(calls=plan,output_schema={"$ref":secret})))
msgs.append(dict(method=method,id=13,params=dict(calls=multi,outputs=outputs,output_schema=schema)))
joined_request = dict(method=method, id=5, params=joined)
msgs.append(joined_request)
msgs.append(dict(method=method,id=16,params=timed))
msgs.append(dict(method="agenticos/planFlow",id=17,params=timed))
data = "".join(json.dumps(dict(m, jsonrpc="2.0"))+"\n" for m in msgs)
for extra in [[], ["--defer-tools", "--parallel-queries"]]:
    raw = subprocess.check_output([binary, "--mcp", "--allow", "board_variation,board_replay,table_compare,text_stats,table_tools", *extra],
                                  input=data, text=True, timeout=15)
    rows = list(map(json.loads, raw.splitlines()))
    replies = {r["id"]: r["result"] for r in rows if "id" in r and "result" in r}
    assert replies[1]["capabilities"]["experimental"][method]["pureOnly"]
    limits = replies[1]["capabilities"]["experimental"][method]["timeout"]
    assert limits["field"]=="timeout_ms" and limits["min"]==1 and limits["max"]==600000 and limits["cooperative"]
    timeout_report(replies[16])
    assert replies[17]["plan_only"] and replies[17]["timeout_ms"]==1 and replies[17]["max_calls"]==16
    assert replies[1]["capabilities"]["experimental"][method]["planning"]["field"] == "plan_only"
    assert replies[1]["capabilities"]["experimental"][method]["condition"]["field"] == "when"
    assert replies[1]["capabilities"]["experimental"][method]["outputs"]["maxFields"] == 16
    assert replies[1]["capabilities"]["experimental"][method]["jsonArguments"]["maxBindings"] == 16
    assert replies[1]["capabilities"]["experimental"][method]["arrayProjection"]["field"]=="each"
    assert replies[1]["capabilities"]["experimental"][method]["pagination"]["maxTotalCalls"]==16
    assert replies[1]["capabilities"]["experimental"][method]["arrayProjection"]["namedFields"]["maxFields"]==16
    assert replies[1]["capabilities"]["experimental"][method]["arrayProjection"]["orderedFields"]["maxFields"]==16
    assert secret not in raw
    assert replies[1]["capabilities"]["experimental"][method]["outputSchema"]["field"] == "output_schema"
    assert replies[11] == denied and replies[13] == projected
    assert next(r for r in rows if r.get("id")==12)["error"]["code"] == -32602
    assert replies[10]==matrix_report
    assert replies[9]==named_report
    assert replies[8]==page_report
    assert replies[14]==shared_report and replies[15]==failure
    assert replies[1]["capabilities"]["experimental"][method]["pagination"]["metadata"]["requireEqual"]
    assert replies[6]==project_report
    assert next(r for r in rows if r.get("id")==7)["error"]["code"]==-32602
    assert replies[5] == summary
    assert replies[2] == expected and replies[3] == projected
    assert next(r for r in rows if r.get("id")==4)["error"]["code"] == -32602
    progress = [r["params"]["progress"] for r in rows if r.get("method") == "notifications/progress"]
    assert progress == [0, 1, 2], progress
print("純計算流程、圍棋提子、權限與進度通知通過")

raw = subprocess.check_output([binary, "--mcp", "--desktop-agent"], text=True, timeout=15,
    input="".join(json.dumps(dict(m,jsonrpc="2.0"))+"\n" for m in [*msgs[:2], joined_request]))
assert json.loads(raw.splitlines()[-1])["result"] == summary
print("JSON 欄位綁定、資料型別、容量與桌面 Agent 通過")

# 僅會列舉、呼叫標準工具的用戶端也能使用相同流程。
tool = "desktop.calculate_flow"
allowed = tool + ",table_tools,table_compare,text_stats"


def standard(flags, plan, deferred=False):
    params = dict(name=tool, arguments=dict(request=json.dumps(plan)))
    if deferred:
        params = dict(name="agenticos.call", arguments=params)
    params["_meta"] = dict(progressToken="standard")
    batch = [*msgs[:2], dict(id=2, method="tools/list", params={}),
             dict(id=3, method="tools/call", params=params)]
    wire = "".join(json.dumps(dict(m, jsonrpc="2.0"))+"\n" for m in batch)
    raw = subprocess.check_output([binary, "--mcp", *flags], input=wire, text=True, timeout=15)
    assert secret not in raw
    rows = list(map(json.loads,raw.splitlines()))
    results = {r["id"]:r["result"] for r in rows if "id" in r}
    progress = [r["params"]["progress"] for r in rows if r.get("method")=="notifications/progress"]
    return {t["name"]:t for t in results[2]["tools"]},results[3],progress


for flags in [["--desktop-agent"], ["--allow",allowed], ["--allow",allowed,"--defer-tools"]]:
    deferred = "--defer-tools" in flags
    tools, answer, progress = standard(flags,joined,deferred)
    if deferred:
        assert set(tools)=={"agenticos.search","agenticos.call"}
    else:
        assert tools[tool]["inputSchema"]["required"]==["request"]
        if "--desktop-agent" in flags:
            assert tools[tool]["annotations"]["readOnlyHint"]
    assert not answer["isError"] and answer["structuredContent"]==summary
    assert json.loads(answer["content"][0]["text"])==summary
    assert progress==[0,1,2,3],progress
    _, answer, progress=standard(flags,project_plan,deferred)
    assert not answer["isError"] and answer["structuredContent"]==project_report
    assert progress==[0,1,2],progress
    _,answer,progress=standard(flags,matrix_plan,deferred)
    assert not answer["isError"] and answer["structuredContent"]==matrix_report
    _,answer,progress=standard(flags,named_plan,deferred)
    assert not answer["isError"] and answer["structuredContent"]==named_report
    _,answer,progress=standard(flags,page_plan,deferred)
    assert not answer["isError"] and answer["structuredContent"]==page_report
    assert progress==[0,0.25,0.5,0.75,1,2],progress
    _, answer, progress=standard(flags,shared_plan,deferred)
    assert not answer["isError"] and answer["structuredContent"]==shared_report
    assert progress==[0,0.25,0.5,0.75,1,2],progress
    _, answer, _=standard(flags,dict(calls=[mismatch,stats("/count")],failure_context=True),deferred)
    assert answer["isError"] and answer["structuredContent"]==failure
    _,answer,_ = standard(flags,timed,deferred)
    assert answer["isError"] and json.loads(answer["content"][0]["text"]) == answer["structuredContent"]
    timeout_report(answer["structuredContent"])

tools, answer, _ = standard(["--allow",allowed,"--deny",tool],joined)
assert tool not in tools and answer["isError"]
for bad, index in [(joined,2), (dict(calls=[dict(name=tool,arguments=dict(request=secret))]),0),
                   (dict(calls=[dict(name="host_log_tail",arguments=dict(path=secret))]),0)]:
    _, answer, _ = standard(["--allow",allowed,"--deny","table_compare"],bad)
    assert answer["isError"] and answer["structuredContent"]==dict(
        ok=False,dispatched=False,failed_index=index,error="unavailable"),answer
print("標準工具清單、呼叫、按需轉接、進度、拒絕清單及禁止巢狀流程通過")

# 按需發現和預檢只檢查外層 schema。錯誤不得帶出 request 原文。
for flags in [["--desktop-agent"], ["--allow",allowed,"--defer-tools"]]:
    deferred = "--defer-tools" in flags
    discovery = dict(name="agenticos.search" if deferred else "desktop.find_tools",
                     arguments=dict(query=tool))
    invalid = dict(name=tool,arguments=dict(request="{"+secret))
    if deferred:
        invalid = dict(name="agenticos.call",arguments=invalid)
    batch = [*msgs[:2], dict(id=2,method="tools/call",params=discovery),
             dict(id=3,method="tools/call",params=invalid)]
    wire = "".join(json.dumps(dict(m,jsonrpc="2.0"))+"\n" for m in batch)
    raw = subprocess.check_output([binary,"--mcp",*flags],input=wire,text=True,timeout=15)
    assert secret not in raw
    replies = {r["id"]:r["result"] for r in map(json.loads,raw.splitlines()) if "id" in r}
    found = replies[2]["structuredContent"]
    names = [t["name"] for t in found["tools"]] if deferred else [m["mcp_name"] for m in found["matches"]]
    assert names[0] == tool, names
    assert replies[3]["isError"]
print("桌面搜尋、按需探索與格式錯誤保密通過")

# 同一流程可設定多個界限，未通過時停止且不輸出中間結果。
for expression, lower, upper in [("-1.5",-2,-1),("0",-0.01,0.01),("9007199254740992",2**53-1,2**53+1)]:
    step = dict(calc, arguments=dict(expression=expression),
                expect=[dict(pointer="/value",gt=lower),dict(pointer="/value",lt=upper)])
    check([step, stats("/result")])
    check([dict(step,expect=[dict(pointer="/value",gte=upper)]),stats("/missing")],
          (0,"expectation_failed"))
print("純計算流程的負數、分數、跨浮點精度界限及失敗即停通過")

# 原生對話能讀取本回合和目前對話的結果。MCP 與獨立 CLI 不得取得對話參照。
for term in ["desktop.calculate_flow", "串接工具", "多步純計算", "chain calculations"]:
    found=json.loads(subprocess.check_output([binary,"--find-tools","ids:"+term,"--json"],timeout=10))
    assert found["matches"][0]==tool,found
assert json.loads(subprocess.check_output([binary,"--find-tools","ids:串接工具結果","--json"]))["matches"][0]=="desktop.transform_tool_result"
assert json.loads(subprocess.check_output([binary,"--find-tools","ids:"+tool,"--json"]))["matches"]==[tool]
record_input={"from":{"call_id":secret,"source":"result"},"pointer":"/stdout"}
direct_source=dict(name="text_stats",arguments=dict(text=record_input))
nested_source=dict(name="table_compare",arguments=dict(request=dict(
    json={"before":None,"after":"id,x","keys":["id"]},bindings={"/before":record_input})))
for source in [direct_source,nested_source]:
    check([source],(0,"invalid_reference"))
    for flags in [["--desktop-agent"],["--allow",allowed],["--allow",allowed,"--defer-tools"]]:
        _,answer,_=standard(flags,dict(calls=[source]),"--defer-tools" in flags)
        assert answer["isError"] and answer["structuredContent"]==dict(
            ok=False,dispatched=False,failed_index=0,error="invalid_reference"),answer
for body,reason in [('[]','expected_object'),('{"calls":[],"calls":[]}','duplicate_key')]:
    r=subprocess.run([binary,"--local-tool","--check",tool,json.dumps({"request":body})],
                     capture_output=True,text=True,timeout=10)
    assert r.returncode and reason in r.stderr,r
print("原生目錄、CLI 與 MCP 對話隔離、輸入格式及重複欄位預檢通過")

# 先檢查規格與圖形，不執行運算或傳回輸入、未知參數名及輸出指標。
dry = dict(plan_only=True, failure_context=True, profile=True)
invalid_calc = dict(calc, arguments=dict(expression=secret))
report = check([invalid_calc, stats("/result"), page_call], **dry)
assert report["max_calls"] == 6 and report["plan"][2]["max_calls"] == 4
assert report["plan"][1] == dict(index=1,tool="text_stats",depends_on=[0],deferred=1,max_calls=1)
assert report["plan"][0]["tool"] == "calculate"
for bad, error in [
    (dict(name="text_diff", arguments=dict(left=field(0,"/result"),right="",context="22")), "invalid_tool_arguments"),
    (dict(name="text_stats", arguments={secret:field(0,"/result")}), "invalid_tool_arguments"),
    (dict(name="text_stats", arguments={}), "invalid_tool_arguments"),
    (dict(name="table_compare", arguments=dict(request=secret)), "invalid_tool_arguments"),
    (dict(stats("/result"),expect=[]), "invalid_expectations"),
    (dict(stats("/result"),steps=[dict(op=secret)]), "invalid_steps"),
    (stats("/result",1), "invalid_reference"),
]:
    failed = check([invalid_calc,bad], (1,error), **dry)
    assert failed["stopped"] == dict(stage="preflight",completed=0) and "plan" not in failed
bindings = {"/one":field(0,"/result"),"/two":field(1,"/result"),"/three":field(0,"/result"),"/four":field("inputs","/key")}
mixed = dict(name="table_compare",arguments=dict(request=dict(json=dict(one=None,two=None,three=None,four=None),bindings=bindings)))
report = check([calc,calc,mixed],inputs=dict(key=secret),**dry)
assert report["plan"][2]["depends_on"] == [0,1] and report["plan"][2]["deferred"] == 1
check([calc,calc,mixed], (2,"missing_reference"),inputs={},**dry)
check([stats("/key","inputs")],(0,"reference_type"),inputs=dict(key=[]),**dry)
check([dict(name="text_diff",arguments=dict(left="",right="",context=field("inputs","/key")))],
      (0,"invalid_tool_arguments"),inputs=dict(key="25"),**dry)
print("流程規劃、呼叫預算、延後驗證、混合引用、失敗保密及靜態規格檢查通過")

# 條件只控制求值。兩條路徑使用同一個工具授權、固定索引與結果規格。
condition = {"from": "inputs", "expect": [dict(pointer="/run", equals=True),
                                         dict(pointer="/tags", each="", type="string")],
             "otherwise": {"result":"略過"}}
guarded = dict(name="calculate", arguments=dict(expression=field("inputs", "/expr")), when=condition)
cases = [dict(run=False), dict(run=True, tags=["x"], expr="3+8"), dict(run=True,tags=[False])]
for index, row in enumerate(cases):
    report = check([guarded, stats("/result")], inputs=row, profile=True)
    assert report["result"]["characters"] == 2
    assert report.get("skipped",[]) == ([] if index == 1 else [0])
    assert [v["calls"] for v in report["profile"]] == [int(index == 1),1]
    if index != 1:
        assert report["result_bytes"][0] == compact(condition["otherwise"])
step = dict(stats("/absent"), when={"from":0,"expect":[dict(pointer="/characters",gt=5)]})
first_step = dict(name="text_stats", arguments=dict(text="abc"))
chain = [first_step, step]
dry_chain = check(chain, plan_only=True)["plan"][1]
assert dry_chain["when"] == {"from":0, "checks":1} and dry_chain["depends_on"] == [0]
assert check(chain)["result"] is None
check(chain, (1,"output_schema_mismatch"), output_schema=dict(type="object"))
check(chain, (1,"missing_output"),outputs=dict(value=field(1,"/absent")))
check([dict(first_step,arguments=dict(text="abcdef")),step],(1,"missing_reference"))
for bad in [None, {}, dict(condition, extra=secret), dict(condition, expect=[]),
            dict(condition, otherwise="x"*4095), dict(condition, expect=[dict(pointer="",gt=secret)]),
            dict(condition, **{"from":0}), dict(condition, **{"from":{"call_id":secret,"source":"stdout"}})]:
    check([dict(guarded,when=bad)],(0,"invalid_condition"),inputs=cases[0])
check([guarded], (0,"unavailable"), ["--deny","calculate"], inputs=cases[0])
check([dict(guarded,arguments={})],(0,"invalid_tool_arguments"),inputs=cases[0])
check([dict(guarded,expect=[])],(0,"invalid_expectations"),inputs=cases[0])
check([dict(guarded,arguments=dict(expression=field(0,"")))],(0,"invalid_reference"),inputs=cases[0])
check([dict(guarded,when=dict(condition,otherwise={"from":0,"pointer":"/result"}))],
      inputs=cases[0],output_schema=dict(required=["from","pointer"]))
overflow = check([guarded],(0,"condition_limit"),inputs=dict(run=True,tags=[0]*4097),failure_context=True)
assert overflow["stopped"] == dict(stage="condition",completed=0)
batch_guard = dict(batch=dict(pointer="/rows"),inputs=dict(rows=cases),calls=[guarded])
for flags in [[], ["--defer-tools"]]:
    allowed_tools = ["--allow",tool+",calculate,text_stats",*flags]
    _,answer,progress = standard(allowed_tools,batch_guard,bool(flags))
    result = answer["structuredContent"]
    assert progress==list(range(7)),progress
    assert [row.get("skipped",[]) for row in result["result"]]==[[0],[],[0]]
    assert [row["result"]["result"] for row in result["result"]]==["略過","11","略過"]
    assert result["completed"]==3
    _,answer,_ = standard(allowed_tools,dict(batch_guard,row_indices=[2,0],profile=True),bool(flags))
    selected=answer["structuredContent"]
    assert [row["index"] for row in selected["result"]]==[0,2] and selected["profile"][0]["calls"]==0
    _,answer,_ = standard(allowed_tools,dict(batch_guard,plan_only=True),bool(flags))
    planned=answer["structuredContent"]
    assert planned["max_calls"]==3 and planned["plan"][0]["when"]=={"from":"inputs","checks":2}
    assert "略過" not in json.dumps(planned,ensure_ascii=False)
print("條件執行、共用輸入、略過替代值、逐筆判斷、選列重跑、權限、進度、CLI 與兩種 MCP 通過")
