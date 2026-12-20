"""核對日誌層級、相鄰上下文、純計算流程及工具授權。"""
import json
import subprocess
import sys

binary = sys.argv[1]


def run(args, data, valid=True):
    r = subprocess.run([binary, *args], input=json.dumps(data, ensure_ascii=False), text=True,
                       capture_output=True, timeout=10)
    assert (r.returncode == 0) == valid, r.stderr
    if valid:
        return json.loads(r.stdout)


lines = ['2026-12-18 08:20:00 [INFO] error count=0', ' WARN: retry',
         '{"severity":"ERR","message":"timeout"}', '    at reader', 'FATAL TIMEOUT',
         'DEBUG [ERROR]', '{"levelname":"notice"}', '', '{"level":', '正常']
req = dict(text='\r\n'.join(lines)+'\r\n', level='error', query='TimeOut', context=2)
expected = run(['--log-query'], req)
assert expected['counts'] == dict(error=2, warn=1, info=2, debug=1, other=4)
assert expected['matched'] == 2 and expected['total'] == 10 and expected['next_offset'] is None
assert [r['line'] for r in expected['rows']] == list(range(1, 8))
assert [r['text'] for r in expected['rows'] if r['hit']] == lines[2:5:2]
assert run(['--log-query'], dict(text='\r'.join(lines), query='正常'))['rows'][0]['line'] == 10
for page in range(2):
    item = run(['--log-query'], dict(req, offset=page, limit=1))
    assert item['next_offset'] == (1 if page == 0 else None)
    assert [v['line'] for v in item['rows'] if v['hit']] == [3+page*2]
assert run(['--log-query'], dict(text='x\n'*4096, offset=4095))['rows'][0]['line'] == 4096
recent = dict(text="ERROR timeout 1\nERROR timeout 2\nERROR health timeout\nERROR timeout 4\n"
                   "INFO timeout 5\nERROR timeout 6", level="error", query="TIMEOUT",
              exclude="HEALTH", newest=True, context=1, limit=2)
page = run(["--log-query"], recent)
assert page["matched"] == 4 and page["counts"]["error"] == 5 and page["next_offset"] == 2
assert [(r["line"], r["hit"]) for r in page["rows"]] == [(3, False), (4, True), (5, False), (6, True)]
older = run(["--log-query"], dict(recent, offset=2))
assert older["next_offset"] is None and [r["line"] for r in older["rows"] if r["hit"]] == [1, 2]
assert not run(["--log-query"], dict(recent, offset=99))["rows"]
assert run(["--log-query"], dict(recent, exclude="timeout"))["matched"] == 0
for invalid in [dict(newest="true"), dict(exclude=1), dict(text=''), dict(text='x\n'*4097), dict(text='a'*49152), dict(context=3),
                dict(limit=41), dict(limit=0), dict(offset=-1), dict(level='oops'), dict(path='/tmp/file')]:
    run(['--log-query'], {**req, **invalid}, False)
# 缺少欄位只在 JSON 物件中判定。非 JSON 與格式錯誤仍能作為前後文。
records=['INFO status 500','{"level":"error","http":{"status":500},"a/b":[{"~id":"Sync"}]}',
         '{"http":{"status":"500"}}','{"http":{"status":null}}','{"level":"info"}','{bad','[]',
         '{"http":{"status":500.0}}']
base=dict(text='\n'.join(records))
def select(mode,pointer='/http/status',**kw):
    result=run(['--log-query'],dict(base,field=dict(pointer=pointer,mode=mode,**kw)))
    return [row['line'] for row in result['rows']]
assert select('exists')==[2,3,4,8]
assert select('missing')==[5]
assert select('number',value=500)==[2,8]
assert select('equals',value='500')==[3]
assert select('contains','/a~1b/0/~0id',value='YN')==[2]
assert select('exists','/a~1b/00')==[]
assert select('exists','/constructor')==[]
spec=dict(mode='number',pointer='/http/status',value=500)
for bad in [dict(spec,pointer='status'),dict(spec,pointer='/~2'),dict(spec,pointer='/x'*33),
            dict(spec,value='500'),dict(spec,value=2**53),dict(spec,mode='missing',value=None),
            dict(spec,mode='contains',value=''),dict(spec,mode='exists'),dict(spec,unknown=1)]:
    run(['--log-query'],dict(base,field=bad),False)
extra=dict(pointer="/a~1b/0/~0id",mode="contains",value="YN")
both=dict(base,field=[spec,extra])
both_page=run(["--log-query"],both)
assert [r["line"] for r in both_page["rows"]]==[2]
either=dict(base,field=[spec,dict(pointer="/http/status",mode="missing")],field_mode="any",
            newest=True,limit=2,context=1)
either_page=run(["--log-query"],either)
assert either_page["matched"]==3 and either_page["next_offset"]==2
assert [r["line"] for r in either_page["rows"] if r["hit"]]==[5,8]
assert run(["--log-query"],dict(either,offset=2))["rows"][1]["line"]==2
assert run(["--log-query"],dict(base,field=[spec]*8,field_mode="all"))["matched"]==2
for bad in [dict(field=[]),dict(field=["/a","missing"]),dict(field=[["/a","missing"]]),dict(field=[spec]*9),dict(field_mode="any"),dict(field=[spec],field_mode="or"),
            dict(field=[spec,dict(extra,pointer="bad")],field_mode="any")]:
    run(["--log-query"],dict(base,**bad),False)
print("日誌複合條件、同一路徑、跳脫、無效條件與跨頁前後文通過")
sample=dict(base,field=spec,context=1,level='error')
field_page=run(['--log-query'],sample)
assert [r['line'] for r in field_page['rows']]==[1,2,3] and field_page['matched']==1
request=dict(name='log_query',arguments=dict(request=json.dumps(dict(base,field=spec,limit=1))),
             collect=dict(pointer='/rows',each='/line',max_pages=2))
assert run(['--local-tool','--calculate-flow'],dict(calls=[request]))['result']['items']==[2,8]
print('JSON 欄位、空值、數字型別、巢狀陣列、特殊鍵、前後文及跨頁通過')
values = [-1.5, 0, 0.25, 500, 599, 600, "500", None, True, [500], {}, 2**53]
numeric = dict(text="\n".join(json.dumps({"ms": n}) for n in values))
for mode, bound, expected_lines in [
    ("gt", 500, [5, 6]), ("gte", 500, [4, 5, 6]),
    ("lt", 0.25, [1, 2]), ("lte", 0.25, [1, 2, 3]),
    ("between", [500, 599], [4, 5]), ("between", [-1.5, 0.25], [1, 2, 3]),
    ("between", [0, 0], [2]),
]:
    item = dict(numeric, field=dict(mode=mode, pointer="/ms", value=bound))
    assert [r["line"] for r in run(["--log-query"], item)["rows"]] == expected_lines
for bad in [[], [0], [1, 0], [0, 1, 2], [False, 1], [None, 0], ["1", 2], [0, 2**53], 1]:
    run(["--log-query"], dict(numeric, field=dict(mode="between", pointer="/ms", value=bad)), False)
interval = dict(numeric, field=dict(mode="between", pointer="/ms", value=[500, 599]),
                context=1, newest=True, limit=1)
interval_page = run(["--log-query"], interval)
assert interval_page["matched"] == 2 and interval_page["next_offset"] == 1
assert [(r["line"], r["hit"]) for r in interval_page["rows"]] == [(4, False), (5, True), (6, False)]
collect = dict(name="log_query", arguments=dict(request=json.dumps(dict(interval, context=0))),
               collect=dict(pointer="/rows", each="/line", max_pages=2))
assert run(["--local-tool", "--calculate-flow"], dict(calls=[collect]))["result"]["items"] == [5, 4]
print("數值上下限、型別、前後文及反向分頁通過")
args = dict(request=json.dumps(req, ensure_ascii=False))
call = dict(name='log_query', arguments=args)
assert run(['--local-tool','log_query'],args) == expected
flow = dict(calls=[call, dict(name='text_stats', arguments={'text':{'from':0,'pointer':'/rows/2/text'}})],
            outputs={'errors':{'from':0,'pointer':'/counts/error'}, 'bytes':{'from':1,'pointer':'/bytes'}})
assert run(['--local-tool','--calculate-flow'],flow)['result'] == {'errors':2,'bytes':len(lines[2].encode())}
msgs = [dict(id=1,method='initialize',params=dict(protocolVersion='2025-11-25')),
        dict(method='notifications/initialized'),dict(id=2,method='tools/call',params=call)]
raw = subprocess.check_output([binary,'--mcp','--allow','log_query'],text=True,
                              input=''.join(json.dumps(dict(m,jsonrpc='2.0'))+'\n' for m in msgs),timeout=10)
assert json.loads(raw.splitlines()[-1])['result']['structuredContent'] == expected
# 統計只看全部命中行，忽略非數值，與頁面及上下文無關。
timings = [dict(level="error", ms=v) for v in [*range(40,0,-1),None,"8",False,[],{},2**53]]
timings += [dict(level="warn",ms=800),dict(level="error",ms=900,msg="ignore")]
stats_query = dict(text="\n".join(map(json.dumps,timings)),stats="/ms",level="error",
                   exclude="ignore",context=2,limit=2,newest=True)
stats_page = run(["--log-query"],stats_query)
assert stats_page["stats"] == dict(count=40,skipped=6,min=1,p50=20,p95=38,max=40)
assert stats_page["matched"] == 46 and stats_page["next_offset"] == 2
assert run(["--log-query"],dict(stats_query,offset=100))["stats"] == stats_page["stats"]
assert run(["--log-query"],dict(stats_query,stats="/other"))["stats"] == dict(
    count=0,skipped=46,min=None,p50=None,p95=None,max=None)
assert run(["--log-query"],dict(text='{"a/b":[{"~":-2.5}]}',stats="/a~1b/0/~0"))["stats"]["p95"] == -2.5
for bad in ["","ms","/~2","/x"*33,"/"+"中"*86,32]:
    run(["--log-query"],dict(stats_query,stats=bad),False)
group_query = dict(text="\n".join(json.dumps(dict(service=k,ms=i)) for i,k in enumerate(
    [500,"500",500,None,True]+list(range(10))))+"\nbad",group_by="/service",stats="/ms",
    context=1,limit=1,newest=True,summary_only=True)
summary = run(["--log-query"],group_query)
assert summary["rows"]==[] and summary["next_offset"] is None
groups=summary["groups"]
assert groups["distinct"]==12 and groups["other"]==2 and groups["skipped"]==3
assert [item["key"] for item in groups["items"]]==[500,"500"]+list(range(8))
assert groups["items"][0]["count"]==2 and groups["items"][0]["stats"]["max"]==2
for bad in ["service","/~2",32]:
    run(["--log-query"],dict(group_query,group_by=bad),False)
# 時段圖依原文跨日合計，明細使用半開區間，保留未記錄時間的相鄰堆疊。
timed = [
    "Dec  9 22:29:59 box daemon.err start",
    "2026-12-09T22:30:00.1+08:00 ERROR busy",
    "    at read 23:12",
    '[23:59:59,998] WARN pending',
    '{"level":"warn","timestamp":"2026-12-10 00:00:00Z","ms":92,"app":"a"}',
    '{"severity":"err","time":"01:29:59-0700","ms":17,"app":"a"}',
    '{"level":"info","@timestamp":"01:30","ms":501,"app":"b"}',
    '{"ts":"01:30:00","message":"22:55"}',
    '2026-12-13 22:31 DEBUG ok',
    '23:59:60 ERROR bad',
    '23:60 ERROR bad',
    'INFO 00:01:00 old',
    '24:00 ERROR bad',
    '[01:00 INFO unmatched',
    '{"timestamp":null,"time":"22:45","level":"error","ms":30,"app":"a"}',
    '{"time":"01:45","timestamp":"oops"}',
]
clock = dict(text="\n".join(timed), hours={})
hour_page = run(["--log-query"],clock)
bins = hour_page["hours"]["bins"]
assert [b["hour"] for b in bins] == list(range(24))
assert hour_page["matched"] == 16 and hour_page["hours"]["skipped"] == 7
assert sum(b["count"] for b in bins) == 9
assert bins[22] == dict(hour=22,count=4,error=3,warn=0,info=0,debug=1,other=0)
assert [bins[i]["count"] for i in (23,0,1)] == [1,1,3]
night = dict(clock,hours={"from":"22:30","until":"01:30"},stats="/ms",group_by="/app",
             context=1,limit=2,newest=True)
night_page = run(["--log-query"],night)
assert night_page["hours"]==hour_page["hours"]
assert night_page["matched"]==6 and night_page["next_offset"]==2
assert night_page["stats"]["p95"]==92 and night_page["groups"]["items"][0]["count"]==3
assert [r["line"] for r in night_page["rows"] if r["hit"]]==[9,15]
assert [r["line"] for r in run(["--log-query"],dict(night,offset=4))["rows"]]==[1,2,3,4,5]
night_summary=run(["--log-query"],dict(night,summary_only=True))
assert night_summary==dict(night_page,rows=[],next_offset=None)
assert run(["--log-query"],dict(clock,hours={"from":"00:00","until":"24:00"}))["matched"]==9
assert run(["--log-query"],dict(clock,hours={"from":"23:59","until":"00:00"}))["matched"]==1
assert run(["--log-query"],dict(clock,hours={"from":"12:00","until":"12:01"}))["matched"]==0
filtered=run(["--log-query"],dict(night,level="error",exclude="busy"))
assert filtered["matched"]==2 and filtered["hours"]["bins"][22]["count"]==2
assert filtered["hours"]["skipped"]==3
nested=run(["--log-query"],dict(text='{"t/s":[{"~k":"[00:19]"}]}\n{"ts":"00:19"}\n00:19 WARN',
                                hours={"pointer":"/t~1s/0/~0k","from":"00:19","until":"00:20"}))
assert [r["line"] for r in nested["rows"]]==[1,3] and nested["hours"]["skipped"]==1
for bad in [True,[],[None,"00:00","01:00"],{"pointer":"ts"},{"pointer":"/~2"},
            {"from":"12:34"},{"until":"24:00"},{"since":"08:00"},{"from":"01:30","until":"01:30"},
            *[{"from":v,"until":"24:00"} for v in ["0:02","24:00","12:60","00:09Z","00:30:00",True,0]],
            {"from":"21:00","until":"24:01"}]:
    run(["--log-query"],dict(clock,hours=bad),False)
clock_call=dict(name="log_query",arguments=dict(request=json.dumps(dict(night,summary_only=True))))
flow=dict(calls=[clock_call],outputs={"errors":{"from":0,"pointer":"/hours/bins/22/error"},
                                      "total":{"from":0,"pointer":"/matched"}})
assert run(["--local-tool","--calculate-flow"],flow)["result"]=={"errors":3,"total":6}
assert b'cli.log_query' in subprocess.check_output([binary,'--find-tools','每小時錯誤'])
print("每日時段、跨日、時區原文、未標時刻、組合篩選及摘要流程通過")
zoned=dict(text='\n'.join([
    '2026-12-18T23:45Z ERROR timeout',
    '[07:45:01.123+0800] WARN retry',
    '{"ts":"05:30:09+05:45","level":"error","ms":14}',
    '{"timestamp":"20:15-03:30","level":"info","ms":33}',
    '07:45 ERROR unknown','trace','08:00+08:00 INFO end']),
    hours={"utc_offset":"+08:00","from":"07:45","until":"08:00"},stats="/ms")
converted=run(["--log-query"],zoned)
assert [r["line"] for r in converted["rows"]]==[1,2,3,4]
assert converted["hours"]["bins"][7]["error"]==2 and converted["hours"]["skipped"]==2
assert converted["hours"]["bins"][8]["count"]==1 and converted["stats"]["p95"]==33
fallback=dict(zoned,hours=dict(zoned["hours"],assume_offset="+0800"))
added=run(["--log-query"],fallback)
assert added["matched"]==5 and added["hours"]["assume_offset"]=="+08:00"
utc=run(["--log-query"],dict(zoned,hours={"utc_offset":"Z"}))
assert utc["hours"]["utc_offset"]=="+00:00" and utc["hours"]["bins"][23]["count"]==4
assert utc["matched"]==7 and utc["rows"][0]["text"].endswith("23:45Z ERROR timeout")
nested_zone=run(["--log-query"],dict(text='{"t":{"a":"00:20+01:00"}}',hours={"pointer":"/t/a","utc_offset":"-0400"}))
assert nested_zone["hours"]["bins"][19]["count"]==1
regional=dict(text='\n'.join([
    '2026-03-08T06:59:59Z WARN spring',
    '2026-03-08T07:00:00Z INFO spring',
    '[2026-11-01T01:30-0400] ERROR early',
    '{"timestamp":"2026-11-01T06:30:00.12Z","level":"error","ms":22}',
    '2026-07-01 05:30 WARN missing zone',
    '05:30Z INFO missing date',
    '2026-02-29T06:30Z ERROR invalid date',
    '2026-01-01T05:30Z INFO winter']),
    hours={"time_zone":"America/New_York","from":"01:00","until":"02:00"},stats="/ms")
ny=run(["--log-query"],regional)
assert [r["line"] for r in ny["rows"]]==[1,3,4]
assert ny["hours"]["bins"][1]["error"]==2 and ny["hours"]["skipped"]==3
assert ny["hours"]["bins"][2]["count"]==0 and ny["hours"]["bins"][3]["count"]==1
assert ny["hours"]["bins"][0]["count"]==1 and ny["stats"]["p50"]==22
regional_default=dict(regional,hours=dict(regional["hours"],assume_offset="Z"))
summer=run(["--log-query"],regional_default)
assert [r["line"] for r in summer["rows"]]==[1,3,4,5] and summer["hours"]["skipped"]==2
assert run(["--log-query"],dict(text='2024-02-29T23:30Z INFO ready',hours=dict(time_zone="Asia/Kathmandu")))["hours"]["bins"][5]["count"]==1
print('日誌地區時區、春季跳時、秋季重複時刻、缺漏與閏日通過')
for bad_zone in [{"time_zone":"America/New_York","utc_offset":"Z"},{"time_zone":"Fake/Unknown"},
                 {"time_zone":"../UTC"},{"time_zone":"EST"},{"time_zone":123},{"assume_offset":"Z"},{"utc_offset":"08:00"},{"utc_offset":"+24:00"},
                 {"utc_offset":"UTC"},{"utc_offset":"Z","assume_offset":"-01:60"},{"utc_offset":0}]:
    run(["--log-query"],dict(clock,hours=bad_zone),False)
assert b'cli.log_query' in subprocess.check_output([binary,'--find-tools','日誌時區換算'])
print('混合時區、半小時及 45 分鐘偏移、跨午夜、未知來源、原始行與分位數通過')
# 明確選定單位。整分邊界以 Python 整數算術獨立核對。
from datetime import datetime, timezone
from zoneinfo import ZoneInfo
epoch_ny = []
for unit,scale in [("s",1),("ms",1000),("us",1000000),("ns",1000000000)]:
    stamps = [t*scale+d for t in (0,3600,1772953200,1793512800) for d in (-1,0,1)]
    lines = [json.dumps({"event":{"at":str(t) if abs(t)>2**53-1 or i%2 else t},
                         "level":"error","ms":i}) for i,t in enumerate(stamps)]
    lines += ['{"event":{"at":"bad"}}','{"event":{"at":null}}','{"event":{"at":true}}',
              '{"event":{"at":9007199254740992}}','{"event":{"at":"1234567890123456789012"}}']
    options = {"unix_unit":unit,"pointer":"/event/at","time_zone":"America/New_York",
               "from":"22:30","until":"03:00","assume_offset":"+08:00"}
    epoch = dict(text="\n".join(lines), hours=options, stats="/ms")
    report = run(["--log-query"],epoch)
    times = [datetime.fromtimestamp(t//scale,timezone.utc).astimezone(ZoneInfo(options["time_zone"])) for t in stamps]
    assert [b["error"] for b in report["hours"]["bins"]] == [sum(v.hour==i for v in times) for i in range(24)]
    assert report["hours"]["skipped"]==5 and report["hours"]["unix_unit"]==unit
    assert [r["line"] for r in report["rows"]]==[i+1 for i,v in enumerate(times) if v.hour*60+v.minute>=1350 or v.hour<3]
    assert report["stats"]["count"]==report["matched"]
    epoch_ny.append((epoch,report))
seconds = dict(text='[3599.999999999] ERROR end\n3600 WARN start\n{"ts":-0.1}\n{"timestamp":"-0.000000001"}\n'
                    '{"time":0.1}\n{"time":0,"ts":"08:30"}\n08:30 INFO mixed\n{"timestamp":"1.1234567890"}')
old = run(["--log-query"],dict(seconds,hours={}))
assert old["hours"]["skipped"]==6 and old["hours"]["bins"][8]["count"]==2
sec = run(["--log-query"],dict(seconds,hours={"unix_unit":"s","utc_offset":"+05:45","assume_offset":"Z"}))
assert sec["hours"]["skipped"]==1
assert [sec["hours"]["bins"][i]["count"] for i in (5,6,14)]==[4,2,1]
for bad in ["", "auto", "seconds", "NS", 1, True, {}, []]:
    run(["--log-query"],dict(seconds,hours={"unix_unit":bad}),False)
assert b'cli.log_query' in subprocess.check_output([binary,'--find-tools','日誌時間戳'])
flow_input = dict(epoch,summary_only=True)
flow_step = dict(name="log_query",arguments={"request":json.dumps(flow_input)})
flow = dict(calls=[flow_step],outputs={"unknown":{"from":0,"pointer":"/hours/skipped"},"hits":{"from":0,"pointer":"/matched"}})
assert run(["--local-tool","--calculate-flow"],flow)["result"]=={"unknown":5,"hits":report["matched"]}
print("Unix 四種單位、UTC 負值、分界、夏令時間、巢狀欄位、舊設定與流程摘要通過")
for report_input,expected_page in epoch_ny+[(regional,ny),(regional_default,summer),(zoned,converted),(fallback,added),(night,night_page),(dict(night,summary_only=True),night_summary),(group_query,summary),(stats_query,stats_page),(recent,page),(sample,field_page),(interval,interval_page),(both,both_page),(either,either_page)]:
    recent_call = dict(name="log_query", arguments=dict(request=json.dumps(report_input)))
    for flags in [["--desktop-agent"], ["--allow", "log_query", "--defer-tools"]]:
        msgs[-1]["params"] = recent_call if flags[0] == "--desktop-agent" else dict(name="agenticos.call", arguments=recent_call)
        raw = subprocess.check_output([binary, "--mcp", *flags], text=True, timeout=10,
            input="".join(json.dumps(dict(m, jsonrpc="2.0"))+"\n" for m in msgs))
        assert json.loads(raw.splitlines()[-1])["result"]["structuredContent"] == expected_page
assert b'cli.log_query' in subprocess.check_output([binary,'--find-tools','app:development.log-viewer'])
print('日誌層級、搜尋、分頁、上下文、界限、MCP 與多步計算通過')

# 只讀完整行，測試寫入、截斷、輪替及非一般檔案。
import os
import tempfile
from pathlib import Path
with tempfile.TemporaryDirectory() as root:
    path = Path(root) / "日誌.log"
    path.write_text("start\n" + "INFO x\n"*50000 + "WARN retry\nERROR partial")
    def tail():
        return json.loads(subprocess.check_output([binary, "--log-tail", str(path), "2"], timeout=5))
    assert tail()["scan_limited"] and tail()["stdout"] == "INFO x\nWARN retry\n"
    with path.open("a") as f:
        f.write(" done\n")
    assert tail()["stdout"] == "WARN retry\nERROR partial done\n"
    path.rename(path.with_suffix(".old"))
    path.write_text("Dec 18 11:11:11 box daemon.err service[1]: timeout\n")
    assert tail()["source"] == str(path)
    assert run(["--log-query"],dict(text=tail()["stdout"]))["counts"]["error"] == 1
    if sys.platform.startswith("linux") and os.geteuid()!=0:
        args = dict(path=str(path),lines="2")
        assert run(["--local-tool","host_log_tail"],args)==tail()
        run(["--local-tool","--calculate-flow"],dict(calls=[dict(name="host_log_tail",arguments=args)]),False)
        msgs[-1]["params"]=dict(name="host_log_tail",arguments=args)
        raw=subprocess.check_output([binary,"--mcp","--allow","host_log_tail"],text=True,
            input="".join(json.dumps(dict(m,jsonrpc="2.0"))+"\n" for m in msgs),timeout=10)
        assert json.loads(raw.splitlines()[-1])["result"]["structuredContent"]==tail()
    path.write_text("")
    assert tail()["stdout"]==""
    link=path.with_suffix(".link")
    link.symlink_to(path)
    fifo=path.with_suffix(".fifo")
    os.mkfifo(fifo)
    for name,count in [(link,2),(root,2),(fifo,1),("relative",2),(path,0),(path,101)]:
        assert subprocess.run([binary,"--log-tail",str(name),str(count)],capture_output=True,timeout=5).returncode
print("日誌尾端完整行、檔案輪替、拒絕連結和管道通過")
