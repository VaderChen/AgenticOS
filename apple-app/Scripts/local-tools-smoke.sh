#!/bin/sh
# 以已封裝的 Mac App 驗證工具目錄、命令列、MCP、剪貼簿及原生介面。
set -eu
app=$(cd "${1:?請提供 AgenticOS.app 路徑}" && pwd)
cd "$(dirname "$0")/.."
helper="$app/Contents/Helpers/agenticos-apple-tools"
test -x "$helper"
codesign --verify --deep --strict "$app"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
/usr/bin/python3 - "$app/Contents/MacOS/AgenticOS" <<'PY'
import json
import subprocess
import tempfile
from pathlib import Path
import sys

def run(*args, data="", ok=True):
    p = subprocess.run([sys.argv[1], *args], input=data, capture_output=True, text=True, timeout=15)
    assert (p.returncode == 0) == ok, (args, p.stderr[:256])
    return p.stdout

def cli(*args, value=None, ok=True):
    return run("--local-tool", *args, data=json.dumps(value), ok=ok)

def mcp(options, calls):
    msgs = [
        {"jsonrpc":"2.0","id":1,"method":"initialize","params":{
            "protocolVersion":"2025-06-18","capabilities":{},
            "clientInfo":{"name":"local-smoke","version":"1"}}},
        {"jsonrpc":"2.0","method":"notifications/initialized"},
        {"jsonrpc":"2.0","id":2,"method":"tools/list"}
    ]
    for n, (tool, arguments) in enumerate(calls, 3):
        msgs.append({"jsonrpc":"2.0","id":n,"method":"tools/call",
                     "params":{"name":tool,"arguments":arguments}})
    data = "".join(json.dumps(m) + "\n" for m in msgs)
    out = run("--mcp", *options, data=data)
    replies = {m["id"]: m["result"] for m in map(json.loads, out.splitlines())}
    assert len(replies) == len(calls) + 2
    return replies

with tempfile.TemporaryDirectory() as tmp:
    profile = dict(data="匯入欄名,內容\n1,私人說明\n2,錯\n2,0\n3,1",
                   rules=[dict(column=1,unique=True),dict(column=2,kind="integer")])
    for view in ("columns","issues","ranges","summary"):
        raw = json.dumps(dict(profile,view=view),ensure_ascii=False)
        req = dict(request=raw)
        expected = json.loads(run("--table-profile","-",data=raw))
        assert expected == json.loads(cli("table_profile",value=req))
        assert expected == mcp(["--allow","table_profile"],[("table_profile",req)])[3]["structuredContent"]
        dispatch = dict(name="table_profile",arguments=req)
        assert expected == mcp(["--allow","table_profile","--defer-tools"],[("agenticos.call",dispatch)])[3]["structuredContent"]
        result = json.dumps(expected,ensure_ascii=False)
        assert "私人說明" not in result
        if view in ("ranges","summary"):
            assert "匯入欄名" not in result
            assert expected["issue_count"] == 3
        if view == "ranges":
            assert expected["items"] == [dict(first_row=1,last_row=3,rows=3)]
    policy = Path(tmp) / "表格規則.json"
    policy.write_text(json.dumps(dict(view="summary",rules=profile["rules"])))
    assert json.loads(run("--table-profile","--policy",str(policy),data=profile["data"])) == expected
    policy.write_text(json.dumps(profile))
    run("--table-profile","--policy",str(policy),data=profile["data"],ok=False)
    print("Mac App 表格品質的四種檢視、規則檔、CLI、本機工具、一般與按需 MCP 一致")
    base = Path(tmp) / "before.info"
    base.write_text("SF:cart.ts\nDA:7,3\nend_of_record")
    now = "SF:cart.ts\nDA:7,0\nend_of_record"
    report = json.loads(run("--coverage-report", "--baseline", str(base), "--current", "-",
                            "--fail-on", "regression", data=now, ok=False))
    assert report["summary"]["regressed"] == 1
    request = dict(request=json.dumps(dict(baseline=base.read_text(),current=now)))
    assert report == json.loads(cli("coverage_report",value=request))
    assert report == mcp([], [("coverage_report",request)])[3]["structuredContent"]
    print("Mac App 的 LCOV 報告、退出條件、本機工具及 MCP 一致")
    baseline = '<testsuite><testcase name="checkout"/></testsuite>'
    current = '<testsuite><testcase name="checkout"><failure/></testcase></testsuite>'
    before = Path(tmp) / "base.xml"
    before.write_text(baseline)
    report = json.loads(run("--junit-report", "--baseline", str(before), "--current", "-",
                            "--fail-on", "regression", data=current, ok=False))
    assert report["summary"]["regressed"] == 1
    request = dict(request=json.dumps(dict(baseline=baseline, current=current)))
    assert report == json.loads(cli("junit_report", value=request))
    assert report == mcp([], [("junit_report", request)])[3]["structuredContent"]
    print("Mac App 的 JUnit 分檔命令、退出條件、本機工具及 MCP 一致")
    good = "<testsuite><testcase name='cart'/></testsuite>"
    bad = good.replace("cart'/>", "cart'><error/></testcase>")
    first = Path(tmp)/"pass.xml"
    first.write_text(good)
    data = json.loads(run("--test-stability","--run",str(first),"--run","-","--run",str(first),
                          "--fail-on","unstable",data=bad,ok=False))
    assert data["summary"]["unstable"] == 1 and data["items"][0]["failure_rate_bps"] == 3333
    request = dict(request=json.dumps(dict(runs=[good,bad,good])))
    assert data == json.loads(cli("test_stability",value=request))
    assert data == mcp([], [("test_stability",request)])[3]["structuredContent"]
    print("Mac App 多輪測試、退出條件、本機工具及 MCP 一致")

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    (root / 'a,"b.txt').write_bytes(b"123")
    (root / "empty").touch()
    (root / "link").symlink_to(root)
    run("--storage-report", "--inventory", str(root / "link"), ok=False)
    inventory = json.loads(run("--storage-report", "--inventory", tmp))
    assert tmp not in inventory["data"]
    direct = json.loads(run("--storage-report", "--directory", tmp, "tree", "--size", ">=1B"))
    assert direct.pop("skipped") == 1 and direct["items"][0]["name"] == 'a,"b.txt'
    arguments = {"request":json.dumps(dict(inventory, size=">=1B"))}
    results = mcp([], [("storage_report", arguments), ("storage_report", {"request":json.dumps({"directory":tmp})})])
    assert dict(direct, scope="") == results[3]["structuredContent"] and results[4]["isError"]
    grouped = json.loads(run("--storage-report", "--directory", tmp, "category"))
    assert grouped["groups"] == 2 and grouped["items"][0]["name"] == "documents"
    filtered = json.loads(run("--storage-report", "--directory", tmp, "file", "--category", "documents", "--size", ">=1B"))
    assert filtered.pop("skipped") == 1 and filtered["excluded"]["count"] == 1
    parameters = {"request":json.dumps(dict(inventory, group="file", category="documents", size=">=1B"))}
    assert filtered == mcp([], [("storage_report", parameters)])[3]["structuredContent"]
    assert filtered == mcp(["--defer-tools"], [("agenticos.call", dict(name="storage_report", arguments=parameters))])[3]["structuredContent"]
    run("--storage-report", "--directory", tmp, "category", "--category", "metadata", ok=False)
    run("--storage-report", "--directory", tmp, "--category", "images", "--category", "video", ok=False)
    print("目錄掃描、類別排行、引號、符號連結與 MCP 清單計算通過")
    (root / 'a,"b.txt').write_bytes(b"1")
    (root / "empty").unlink()
    (root / "other").write_bytes(b"12345678")
    new = json.loads(run("--storage-report", "--inventory", tmp))
    delta = json.loads(run("--storage-report", "--compare", "-", tmp, "category", "--size", ">=1B",
                           "--category", "documents", data=json.dumps(inventory)))
    assert delta["items"][0]["delta_bytes"] == "-2"
    assert delta["baseline_excluded"]["count"] == delta["excluded"]["count"] == 1
    diff = json.loads(run("--storage-report", "--compare", "-", tmp, data=json.dumps(inventory)))
    assert diff["summary"]["delta_bytes"] == "6" and diff["summary"]["removed_groups"] == 1
    assert [row["delta_bytes"] for row in diff["items"]] == ["8", "-2", "0"]
    assert diff.pop("skipped") == 1 and diff.pop("baseline_skipped") is None
    change = {"request":json.dumps(dict(new, baseline=inventory["data"]))}
    assert mcp([], [("storage_report",change)])[3]["structuredContent"] == dict(diff,scope="")
    print("Mac 容量清單保存、目錄重掃及 MCP 基準比較通過")
    (root / "另一份").write_bytes(b"12345678")
    (root / "不同內容").write_bytes(b"abcdefgh")
    duplicates = json.loads(run("--storage-report", "--duplicates", tmp, "--size", "8B"))
    assert duplicates["groups_found"] == 1 and duplicates["duplicate_logical_bytes"] == 8
    assert duplicates["bytes_hashed"] == 24 and duplicates["excluded_size"] == 1
    assert {f["path"] for f in duplicates["groups"][0]["files"]} == {"other", "另一份"}
    run("--storage-report", "--duplicates", str(root / "link"), ok=False)
    run("--storage-report", "--duplicates", tmp, "--size", "2MiB..1MiB", ok=False)
    summary = json.loads(run("--storage-report", "--duplicates", tmp, "--summary", "--size", "8B"))
    assert summary == dict(duplicates, groups=[], summary_only=True)
    page = json.loads(run("--storage-report", "--duplicates", tmp, "--offset", "0", "--limit", "1", "--size", "8B"))
    assert page == dict(duplicates, offset=0)
    run("--storage-report", "--duplicates", tmp, "--summary", "--limit", "1", ok=False)
    space = json.loads(run("--storage-report", "--duplicates", tmp, "--private", "--size", "8B"))
    assert space["groups"][0]["space"] == space["space"]
    assert space["groups"][0]["duplicate_logical_bytes"] == 8
    assert json.loads(run("--storage-report", "--duplicates", tmp, "--summary", "--private", "--size", "8B")) == dict(
        space, groups=[], summary_only=True)
    run("--storage-report", "--duplicates", tmp, "--private", "--private", ok=False)
    blocked = mcp([], [("directory_duplicate_files_by_size", {"path":tmp,"size":"8B"}),
                       ("directory_duplicate_files_page", {"path":tmp, "size":"", "offset":"0", "limit":"0"}),
                       ("directory_duplicate_space", {"path":tmp, "size":"", "offset":"0", "limit":"0"}),
                       ("storage_report", {"request":json.dumps({"duplicates":tmp})})])
    assert all(blocked[i]["isError"] for i in (3,4,5,6))
    print("Mac 本機重複檔案分頁、摘要、篩選與 MCP 權限分離通過")

# 只讀檔案摘要，不把網頁內容或主機資料夾公開給 MCP。
import hashlib
package = Path("../apps/mahjong.aosapp").resolve()
raw = package.read_bytes()
manifest = json.loads(raw)
summary = json.loads(run("--app-info", str(package)))
assert summary == {**{k:manifest[k] for k in ("id", "name", "category", "revision")},
                   "file":package.name, "size":len(raw), "sha256":hashlib.sha256(raw).hexdigest()}
assert mcp([], [("app_package_info", {"path":str(package)})])[3]["isError"]
run("--app-info", ok=False)
run("--app-info", str(package), "extra", ok=False)
with tempfile.TemporaryDirectory() as folder:
    bad = Path(folder) / "測試.aosapp"
    bad.write_bytes(b'{"id":"invalid"}')
    run("--app-info", str(bad), ok=False)
    with bad.open("wb") as large:
        large.truncate(64 * 1024 * 1024 + 1)
    run("--app-info", str(bad), ok=False)
    other = bad.with_suffix(".txt")
    other.write_bytes(raw)
    run("--app-info", str(other), ok=False)
assert package.read_bytes() == raw
print("Mac 套件摘要、檔案雜湊、錯誤格式、超限與 MCP 檔案權限隔離通過")

tools = json.loads(cli("--list"))["tools"]
names = {t["name"] for t in tools}
assert names == set(cli("--list", "--names").splitlines())
assert len(names) == len(tools)
assert {"weighted_average","table_query","calculate","json_tools","desktop.calculate_flow"} <= names
assert not names.intersection({"curl","provider_profile","system_load","desktop.open_app","host_file_compare"})
assert set(cli("--list","--names","--allow","calculate,raid_capacity","--deny","raid_capacity").splitlines()) == {"calculate"}
cli("--list","--allow","curl,calculate",ok=False)
cli("--check","cli.curl",value={},ok=False)
cli("--describe","provider_profile",ok=False)
cli("calculate",value={"expression":"invalid"},ok=False)
run("--mcp","--desktop-agent",ok=False)
blocked = json.loads(cli("--calculate-flow",value={"calls":[{"name":"provider_profile","arguments":{}}]},ok=False))
assert blocked["ok"] is False and blocked["dispatched"] is False

diff = {"left":"舊版\r\n尾","right":"新版\n尾","context":"1"}
patch = json.loads(cli("text_diff", value=diff))["text"]
assert json.loads(cli("text_patch",value={"text":diff["left"],"patch":patch}))["text"] == diff["right"]
cli("text_diff",value=dict(diff,context="21"),ok=False)
cli("text_diff",value=dict(diff,right="x"*32769),ok=False)
cli("text_patch",value={"text":"", "patch":"x"*32769},ok=False)
cli("text_patch",value={"text":"不相符", "patch":patch},ok=False)
cli("--describe","host_text_diff",ok=False)
batch = mcp(["--defer-tools","--allow","text_patch_reverse"],[
    ("agenticos.call", {"name":"text_patch_reverse","arguments":{"text":diff["right"],"patch":patch}}),
    ("agenticos.call", {"name":"text_patch","arguments":{"text":diff["left"],"patch":patch}})])
assert batch[3]["structuredContent"]["text"] == diff["left"] and batch[4]["isError"]

# 以回撥日同一個當地時刻驗證兩種 UTC 時差，不得合併成一場。
windows = {"at":"2026-11-01T00:00:00Z","minutes":30,"days":1,"people":[
    {"name":"Sam","zone":"America/New_York","weekdays":"7","hours":"01:15-01:45"}]}
args = {"request":json.dumps(windows)}
times = json.loads(cli("meeting_windows",value=args))
assert [row["start"] for row in times["items"]] == ["2026-11-01T05:15:00Z","2026-11-01T06:15:00Z"]
assert mcp([], [("meeting_windows",args)])[3]["structuredContent"] == times
print("跨時區排程回撥時段、App CLI 及 MCP 一致")

# 第一個算式刻意不能計算。規劃時只檢查輸入規格，執行時才會拒絕。
flow = {"plan_only":True,"failure_context":True,"calls":[
    {"name":"calculate","arguments":{"expression":"DO_NOT_ECHO"}},
    {"name":"text_stats","arguments":{"text":{"from":0,"pointer":"/result"}}}]}
plan = json.loads(cli("--calculate-flow",value=flow))
assert json.loads(cli("--plan-flow",value=dict(flow,plan_only=False))) == plan
assert plan["completed"] == 0 and plan["max_calls"] == 2 and "result" not in plan
assert plan["plan"][1]["depends_on"] == [0] and "DO_NOT_ECHO" not in str(plan)
call = ("desktop.calculate_flow",{"request":json.dumps(flow)})
assert mcp([], [call])[3]["structuredContent"] == plan
assert mcp(["--defer-tools"], [("agenticos.call",dict(name=call[0],arguments=call[1]))])[3]["structuredContent"] == plan
denied = json.loads(cli("--calculate-flow","--deny","text_stats",value=flow,ok=False))
assert denied["failed_index"] == 1 and denied["error"] == "unavailable" and "plan" not in denied
runtime = json.loads(cli("--calculate-flow",value=dict(flow,plan_only=False),ok=False))
assert runtime["failed_index"] == 0 and runtime["error"] == "invalid_input"
print("流程預檢與實際運算分離、MCP 權限與資料保密通過")
optional = {"batch":{"pointer":"/rows"},"inputs":{"rows":[{"expr":"137 * 2"},{"expr":""},{"expr":" "}]},
    "calls":[{"name":"text_stats","arguments":{"text":{"from":"inputs","pointer":"/expr"}}},
             {"name":"calculate","arguments":{"expression":{"from":"inputs","pointer":"/expr"}},
              "when":{"from":0,"expect":[{"pointer":"/non_space","gt":0}],"otherwise":{"result":"未填"}}}],
    "outputs":{"答案":{"from":1,"pointer":"/result"}}}
answer = json.loads(cli("--calculate-flow",value=optional))
assert [row["result"]["答案"] for row in answer["result"]] == ["274","未填","未填"]
assert [row.get("skipped",[]) for row in answer["result"]] == [[],[1],[1]]
params = {"request":json.dumps(optional)}
assert mcp([],[(call[0],params)])[3]["structuredContent"] == answer
assert mcp(["--defer-tools"],[("agenticos.call",dict(name=call[0],arguments=params))])[3]["structuredContent"] == answer
print("Mac App 依條件略過空白算式，批次 CLI、標準及按需 MCP 回覆一致")
batch = dict(batch={"pointer":"/rows","id":"/key"}, inputs={"rows":[{"key":"A","expr":"5*8"},{"key":"B","expr":"9+3"}]},
             calls=[{"name":"calculate","arguments":{"expression":{"from":"inputs","pointer":"/expr"}}}],
             outputs={"total":{"from":0,"pointer":"/result"}})
expected_batch = json.loads(cli("--calculate-flow",value=batch))
assert expected_batch["result"] == [{"index":0,"id":"A","result":{"total":"40"}},{"index":1,"id":"B","result":{"total":"12"}}]
assert mcp([], [(call[0],{"request":json.dumps(batch)})])[3]["structuredContent"] == expected_batch
print("同一批資料在 Mac App 命令列與 MCP 回覆一致")
batch["timeout_ms"] = 30000
assert json.loads(cli("--plan-flow",value=batch))["timeout_ms"] == 30000
query = json.dumps(batch)
bounded = dict(expected_batch, timeout_ms=30000)
assert json.loads(cli("--calculate-flow",value=batch)) == bounded
assert mcp([], [(call[0],{"request":query})])[3]["structuredContent"] == bounded
assert mcp(["--defer-tools"], [("agenticos.call",dict(name=call[0],arguments={"request":query}))])[3]["structuredContent"] == bounded
print("Mac App 流程時限在預檢、CLI、標準與按需 MCP 一致")
batch["continue_on_error"] = True
batch["inputs"]["rows"].insert(1, {"key":"HIDDEN_ROW","expr":"1/0"})
partial = json.loads(cli("--calculate-flow", value=batch, ok=False))
assert partial["error"] == "batch_rows_failed" and partial["batch"]["failed"] == 1
assert partial["result"][1] == {"index":1,"error":"invalid_input","failed_index":0}
assert partial["result"][2]["result"] == {"total":"12"} and "HIDDEN_ROW" not in json.dumps(partial)
reply = mcp([], [(call[0],{"request":json.dumps(batch)})])[3]
assert reply["isError"] and reply["structuredContent"] == partial
print("Mac App 逐筆失敗時的 CLI 結束碼、MCP 錯誤狀態與成功結果通過")

batch["row_indices"] = [item["index"] for item in partial["result"] if "error" in item]
batch["inputs"]["rows"][1]["expr"] = "7*6"
plan = json.loads(cli("--plan-flow",value=batch))
assert plan["max_calls"] == 1 and plan["batch"]["row_indices"] == [1] and plan["timeout_ms"] == 30000
retried = json.loads(cli("--calculate-flow",value=batch))
assert retried["result"] == [{"index":1,"id":"HIDDEN_ROW","result":{"total":"42"}}]
assert retried["batch"]["total_rows"] == 3 and retried["batch"]["completed"] == 1
assert mcp([],[(call[0],{"request":json.dumps(batch)})])[3]["structuredContent"] == retried
print("Mac App 選取原第 2 筆的預檢、CLI 與 MCP 結果一致")

table = {"text":"品項,金額\n鍵盤,1140\n滑鼠,340\n鍵盤,810","from":"csv","to":"records",
         "query":json.dumps({"header":True,"group_by":[1],"sum":[2]})}
pivot_data = "門市,月份,收入\n北,一月,80\n北,一月,40\n北,二月,60\n南,一月,30"
pivot_query = dict(header=True,group_by=[1],pivot=[2],sum=[3],avg=[3],pivot_totals=True,pivot_column_totals=True)
raw = json.dumps(pivot_query)
pivot = {"from":"csv","to":"json","text":pivot_data,"query":raw}
expected_pivot = json.loads(cli("table_query",value=pivot))
assert json.loads(expected_pivot["text"])[-1] == ["total","150","50","60","60","210","52.5"]
assert json.loads(run("--table","csv","json","--query",raw,data=pivot_data)) == json.loads(expected_pivot["text"])
assert mcp(["--allow","table_query"],[("table_query",pivot)])[3]["structuredContent"] == expected_pivot
dispatch = {"name":"table_query","arguments":pivot}
assert mcp(["--allow","table_query","--defer-tools"],[("agenticos.call",dispatch)])[3]["structuredContent"] == expected_pivot
run("--table","csv","json","--query",'{"header":true,"pivot_column_totals":true}',data=pivot_data,ok=False)
workflow = {"name":"pivot-review","arguments":{"from":"csv","text":pivot_data,"query":json.dumps({"group_by":[1],"pivot":[2],"avg":[3],"sum":[3]})}}
missing_key = dict(workflow,arguments=dict(workflow["arguments"],query='{"group_by":[1]}'))
bad_query = dict(workflow,arguments=dict(workflow["arguments"],query='{"group_by":[1],"pivot":[2],"pivot":[3]}'))
def prompt_calls(allowed):
    requests = [{"jsonrpc":"2.0","id":0,"method":"initialize","params":{
        "protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"pivot","version":"1"}}},
        {"jsonrpc":"2.0","method":"notifications/initialized"}]
    calls = [("agenticos/checkPrompt",workflow),("agenticos/runPrompt",workflow),("prompts/get",workflow),
             ("agenticos/runPrompt",missing_key),("agenticos/checkPrompt",bad_query),("prompts/list",{})]
    requests.extend(dict(jsonrpc="2.0",id=i,method=method,params=params)
                    for i,(method,params) in enumerate(calls,1))
    replies = run("--mcp","--allow",allowed,data="".join(json.dumps(m)+"\n" for m in requests))
    return {m["id"]:m for m in map(json.loads,replies.splitlines())}
granted = prompt_calls("table_query")
assert granted[1]["result"]["dispatched"] is False
assert granted[2]["result"]["results"][0]["result"] == expected_pivot
assert "pivot_column_totals" in granted[3]["result"]["messages"][0]["content"]["text"]
assert "error" in granted[4] and "error" in granted[5]
assert "pivot-review" in {item["name"] for item in granted[6]["result"]["prompts"]}
denied = prompt_calls("calculate")
assert all("error" in denied[i] for i in [1,2,3])
assert "pivot-review" not in {item["name"] for item in denied[6]["result"]["prompts"]}
print("樞紐列、欄與全表統計通過，Mac CLI、一般與按需 MCP 相同")
expected = json.loads(cli("table_query",value=table))
assert {v["品項"]:v["sum_2"] for v in json.loads(expected["text"])} == {"鍵盤":"1950","滑鼠":"340"}
calls = [("table_query",table), ("provider_profile",{}), ("calculate",{"expression":"137*2"})]
regular = mcp([],calls)
assert regular[2]["tools"] == tools
assert all(t["annotations"]["readOnlyHint"] and not t["annotations"]["openWorldHint"] for t in tools)
assert regular[3]["structuredContent"] == expected
assert regular[4]["isError"] and regular[5]["structuredContent"]["result"] == "274"
limited = mcp(["--allow","calculate"],calls)
assert [t["name"] for t in limited[2]["tools"]] == ["calculate"]
assert limited[3]["isError"] and not limited[5]["isError"]
deferred = mcp(["--defer-tools"],[("agenticos.search",{"query":"table_query"})] +
               [("agenticos.call",{"name":tool,"arguments":params}) for tool,params in calls])
assert {t["name"] for t in deferred[2]["tools"]} == {"agenticos.search","agenticos.call"}
assert "table_query" in {t["name"] for t in deferred[3]["structuredContent"]["tools"]}
assert deferred[4]["structuredContent"] == expected
assert deferred[5]["isError"] and deferred[6]["structuredContent"]["result"] == "274"
meal='{"items":[{"meal":"午餐","from":2,"to":3,"name":"白米","amount":"200","unit":"g","stock":"100","pack_size":"500","pack_price":"48"},{"meal":"午餐","from":2,"to":3,"name":"雞蛋","amount":"2","unit":"顆","stock":"1","pack_size":"6","pack_price":"60"},{"meal":"晚餐","from":1,"to":1,"name":"白米","amount":"1/4","unit":"kg"},{"meal":"晚餐","from":1,"to":1,"name":"蔥"}]}'
plan=json.loads(run("--meal-plan","-",data=meal))
assert plan["total"]=="108.00" and plan["buy_count"]==2 and plan["items"][0]["left"]=="50"
payload=dict(request=meal)
assert json.loads(cli("meal_plan",value=payload)) == plan
assert mcp([], [("meal_plan",payload)])[3]["structuredContent"] == plan
print("多餐備料的 App CLI 和 MCP 輸出一致")
# Mac App 直接讀取標準輸入，與表單、本機工具和 MCP 的配對規則相同。
events = [dict(method=method,params=dict(threadId="private",turnId="1",item=dict(
    type="mcpToolCall",id="a",server="files",tool="read",status=state,durationMs=ms)))
    for method,state,ms in [("item/started","inProgress",None),("item/completed","completed",12)]]
stream = "\n".join(map(json.dumps,events))
summary = json.loads(run("--tool-profile","-",data=stream))
assert summary["total"] == 1 and summary["duration_sum_ms"] == 12 and not summary["partial"]
assert "private" not in json.dumps(summary)
payload = dict(request=json.dumps(dict(stream=stream)))
assert json.loads(cli("tool_profile",value=payload)) == summary
assert mcp([], [("tool_profile",payload)])[3]["structuredContent"] == summary
comparison = json.dumps(dict(baseline=stream,stream=stream.replace('"durationMs": 12', '"durationMs": 19')))
report = json.loads(run("--tool-profile","-",data=comparison))
assert report["delta"]["p95_ms"] == 7 and "private" not in json.dumps(report)
payload = dict(request=comparison)
assert json.loads(cli("tool_profile",value=payload)) == report
assert mcp([], [("tool_profile",payload)])[3]["structuredContent"] == report
print("Mac App 的工具效能串流與前後比較在 CLI 和本機 MCP 一致")
# 依用量排序後，第二頁的超額索引仍須對應第 0 筆，不能把歷史總量算進去。
records = [
    {"model":"small","type":"event_msg","payload":{"type":"token_count","info":{
        "model_context_window":90, "last_token_usage":{"input_tokens":80,"output_tokens":5},
        "total_token_usage":{"input_tokens":1200,"output_tokens":200}}}},
    {"model":"large","context_size":200,"usage":{"prompt_tokens":120,"completion_tokens":10,
        "prompt_tokens_details":{"cached_tokens":60}}},
    {"model":"large","params":{"tokenUsage":{"modelContextWindow":100,
        "last":{"inputTokens":80,"outputTokens":20,"reasoningOutputTokens":10}}}}
]
calls = []
for offset in range(2):
    request = dict(group_by="model",context_window="auto",reserve_output=20,limit=1,offset=offset,records=records)
    calls.append(("usage_report",{"request":json.dumps(request)}))
pages = [json.loads(cli(tool,value=args)) for tool,args in calls]
assert [p["items"][0]["model"] for p in pages] == ["large","small"]
assert [p["items"][0]["context"]["exceeded"] for p in pages] == [[],[0]]
assert [p["items"][0]["context"]["minimum_remaining"] for p in pages] == [0,-10]
assert all(p["total_tokens"] == 315 and p["context"]["exceeded"] == [0] for p in pages)
assert pages[0]["items"][0]["cache_hit_ratio"] == 0.5 and pages[0]["items"][0]["reasoning_ratio"] == 0.5
for replies in (mcp([],calls), mcp(["--defer-tools"],[
        ("agenticos.call",{"name":tool,"arguments":args}) for tool,args in calls])):
    assert [replies[i]["structuredContent"] for i in (3,4)] == pages
print("Codex 與 LocalAI 混合用量、上下文餘量及分頁索引通過")
rates = [{"input":"2","cached":"0.5","output":"8"},{"model":"small","input":"0","output":"0"}]
priced = dict(records=records, group_by="model", rates=rates, budget="0.0005", context_window="auto")
args = {"request":json.dumps(priced)}
estimate = json.loads(cli("usage_report", value=args))
assert estimate["cost"] == dict(minimum="0.00043", maximum="0.00055", budget="0.0005", status="uncertain",
                                priced=3, unpriced=[], unknown_cache=[2])
assert estimate["items"][1]["cost"]["maximum"] == "0"
assert mcp([], [("usage_report", args)])[3]["structuredContent"] == estimate
deferred = [("agenticos.call", {"name":"usage_report","arguments":args})]
assert mcp(["--defer-tools"], deferred)[3]["structuredContent"] == estimate
print("Mac App 混合費率、預算區間、零費率模型與兩種 MCP 呼叫通過")
events = '\n'.join([
    'data: {"choices":[{"delta":{"content":"ignore me"}}]}',
    'data: {"model":"a","choices":[],"usage":{"prompt_tokens":3,"completion_tokens":1}}',
    'data: [DONE]',
    '{"method":"thread/tokenUsage/updated","params":{"threadId":"t","tokenUsage":{"last":{"inputTokens":7,"outputTokens":2},"total":{"inputTokens":17,"outputTokens":9}}}}'
])
events += '\n' + events.splitlines()[-1]
summary = json.loads(run("--usage-report", "--events", data=events))
assert summary["total_tokens"] == 13 and summary["stream"] == dict(events=4, skipped=1, duplicates=1)
args = {"request":json.dumps(dict(events=events))}
assert mcp([], [("usage_report",args)])[3]["structuredContent"] == summary
assert mcp(["--defer-tools"], [("agenticos.call",{"name":"usage_report","arguments":args})])[3]["structuredContent"] == summary
print("本機事件串流、重複快照與兩種 MCP 入口通過")
print(f"CLI 與 MCP 一致，共 {len(names)} 項，按需探索及權限檢查通過")
PY
xcrun --sdk macosx swiftc -parse-as-library -target arm64-apple-macos14.0 -swift-version 5 \
    Sources/AppAppearance.swift Sources/LocalToolsWindow.swift Sources/LocalToolForms.swift Sources/LocalToolReports.swift Sources/LocalDuplicateFiles.swift Sources/LocalDiskUsage.swift Sources/LocalFolderComparison.swift Scripts/local-tools-smoke.swift \
    -o "$work/local-tools-smoke"
shift
AGENTICOS_FORM_FIXTURE="$work/form-calls.json" "$work/local-tools-smoke" "$helper" "$@"
/usr/bin/python3 - "$app/Contents/MacOS/AgenticOS" "$work/form-calls.json" <<'PY'
import json
import subprocess
import sys

with open(sys.argv[2]) as file:
    cases = json.load(file)
assert cases
# 真正使用視窗複製出的 JSON-RPC 請求，逐筆比對 App CLI、MCP 和表單輸出。
initialize = {"jsonrpc":"2.0","id":0,"method":"initialize","params":{
    "protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"form-smoke","version":"1"}}}
initialized = {"jsonrpc":"2.0","method":"notifications/initialized"}
messages = [initialize, initialized]
tool_fields = {
    "table_query": {"text","from","to","query"},
    "text_diff": {"left","right","context"},
    "text_diff_ranges": {"left","right","context"},
    "text_diff_select": {"left","right","context","hunks"},
    "text_diff_whitespace": {"left","right","context","whitespace"},
    "text_patch": {"text","patch"},
    "text_patch_reverse": {"text","patch"},
    "cron_preview": {"expression","after","count"},
    "cron_overlap": {"expression","other","after","count"},
    "cron_windows": {"expression","other","after","count","minutes","other_minutes"},
}
for i, case in enumerate(cases, 1):
    request = case["request"]
    name = request["params"]["name"]
    arguments = request["params"]["arguments"]
    assert set(arguments) == tool_fields.get(name, {"request"})
    assert all(isinstance(v, str) for v in arguments.values())
    cli = subprocess.check_output([sys.argv[1], "--local-tool", name],
            input=json.dumps(arguments), text=True, timeout=10)
    assert json.loads(cli) == case["result"], name
    messages.append(dict(request, id=i))
responses = subprocess.check_output([sys.argv[1], "--mcp"],
    input="".join(json.dumps(m) + "\n" for m in messages), text=True, timeout=15)
by_id = {r["id"]: r for r in map(json.loads, responses.splitlines())}
for i, case in enumerate(cases, 1):
    name = case["request"]["params"]["name"]
    result = by_id[i]["result"]
    assert not result["isError"] and result["structuredContent"] == case["result"], name
print(f"{len(cases)} 組表單、App CLI、MCP 實際結果相同")
PY
