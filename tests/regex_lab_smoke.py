"""驗證 CLI、桌面與 MCP 使用相同的 Unicode 座標和取代規則。"""
import json
import subprocess
import sys

binary = sys.argv[1]


def run(*args, data="", ok=True):
    result = subprocess.run([binary, *args], input=data, text=True, capture_output=True, timeout=12)
    assert (result.returncode == 0) == ok, (args[:2], result.stderr)
    if ok:
        return json.loads(result.stdout)


request = dict(text="😀甲=23\n乙=5", pattern=r"(?P<key>\p{Han})=(\d+)", replacement="${key}: $2")
args = dict(request=json.dumps(request, ensure_ascii=False))
expected = run("--regex", request["pattern"], "--replace", request["replacement"], data=request["text"])
assert expected["count"] == 2 and expected["groups"] == [None, "key", None]
assert expected["matches"][0]["spans"] == [[1, 5], [1, 2], [3, 5]]
assert expected["preview"] == "😀甲: 23\n乙: 5"
assert run("--regex-ui", data=args["request"]) == expected
assert run("--local-tool", "regex_test", json.dumps(args)) == expected
for query in ("純文字搜尋取代","literal find replace","日誌前後文","regex context lines","正規表現の前後行","정규식 앞뒤 줄","依範本擷取", "regex format matches", "正規表現テンプレート抽出", "정규식 템플릿 추출", "regex extract csv", "正規表示式擷取 CSV", "指定筆次取代", "app:development.regex", "正規表示式", "regex", "regex tester", "regex lab", "regex split", "排除符合行", "regex filter lines",
              "regular expression", "正規表現テスト", "정규식 테스트"):
    hits = run("--find-tools", query, "--json")["matches"]
    assert hits and hits[0]["tool"]["name"] == "regex_test", (query, hits[:1])
for deferred in (False, True):
    params = dict(name="regex_test", arguments=args)
    if deferred:
        params["steps"] = [dict(op="select", pointer="/preview"),
                           dict(op="regex_lines", pattern="^😀", lines="keep", after_context=1),
                           dict(op="regex_replace", pattern=": ", replacement="="),
                           dict(op="regex_split", pattern=r"\n")]
        params = dict(name="agenticos.call", arguments=params)
    messages = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized"), dict(id=2, method="tools/call", params=params)]
    data = "".join(json.dumps(dict(jsonrpc="2.0", **r))+"\n" for r in messages)
    command = [binary, "--mcp", "--allow", "regex_test"] + (["--defer-tools"] if deferred else [])
    out = subprocess.check_output(command, text=True, input=data, timeout=12)
    result = json.loads(out.splitlines()[-1])["result"]
    assert not result["isError"], result
    content = result["structuredContent"]
    assert (json.loads(content["text"]) == ["😀甲=23","乙=5"]) if deferred else (content == expected)
first = run("--regex", "(x)?a", "--replace", "$$1", data="a"*42)
assert first["count"] == 42 and first["next_offset"] == 40 and first["preview"] == "$1"*42
assert first["matches"][0]["spans"][1] is None
last = run("--regex", "a", "--offset", "40", data="a"*42)
assert len(last["matches"]) == 2 and last["next_offset"] is None
assert run("--regex", "^a.$", "--flags", "im", data="Ax\nax")["count"] == 2
assert run("--regex", "^.$", "--flags", "s", data="\n")["count"] == 1
assert run("--regex", "^|$", "--replace", "|", data="😀")["preview"] == "|😀|"
assert run("--regex", "Z", data="a")["preview"] is None
for invalid in [dict(pattern="("), dict(pattern=""), dict(flags="g"), dict(offset=99),
                dict(pattern="x", text="x"*2049), dict(text="x"*32769),
                dict(pattern="(.*)", text="x"*30000, replacement="$1$1$1")]:
    data = json.dumps({**request, **invalid})
    run("--regex", data=data, ok=False)
    assert "error" in run("--regex-ui", data=data)
print("正規表示式 CLI、桌面、MCP、群組、分頁、界限與旗標通過")

sample = "甲=007 乙=5"
records = [{"key":"甲","$2":"007"},{"key":"乙","$2":"5"}]
pattern = request["pattern"]
result = run("--regex", pattern, "--records", "--flags", "i", data=sample)
assert result["records"] == records and result["preview"] is None
assert run("--regex", "(x)?(a*)b", "--records", data="b")["records"] == [{"$1":None,"$2":""}]
assert run("--regex", "x", "--records", "--offset", "40", data="x"*43)["records"] == [{"$0":"x"}]*43
assert run("--regex", "z", "--records", data=sample)["records"] == []
assert run("--regex", "^|$", "--records", data="🍎")["records"] == [{"$0":""}]*2
run("--regex", pattern, "--records", "--replace", "", data=sample, ok=False)
run("--regex", "((.+))", "--records", data='"'*17000, ok=False)
steps = [dict(op="regex_records", pattern=pattern, flags="i")]
assert run("--transform", json.dumps(steps), data=sample) == records
steps.append(dict(op="table", action="convert", **{"from":"records"}, to="csv"))
messages = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized"),
            dict(id=2, method="tools/call",params=dict(name="regex_test",arguments=dict(
                request=json.dumps(dict(text=sample, pattern=pattern, records=True))))),
            dict(id=3, method="tools/call",params=dict(name="data_pipeline",arguments=dict(
                text=sample, steps=json.dumps(steps))))]
source = ",甲 = 1;;乙=2,"
parts = ["","甲:1","","乙:2",""]
pipeline = [dict(op="regex_replace",pattern=r"\s*=\s*",replacement=":"),
            dict(op="regex_split",pattern="([,;])")]
assert run("--transform",json.dumps(pipeline),data=source) == parts
assert run("--regex","^|$","--split",data="😀")["parts"] == ["","😀",""]
assert run("--regex","z","--split",data=sample)["parts"] == [sample]
assert run("--regex","x","--split","--offset","40",data="x"*43)["parts"] == [""]*44
run("--regex","x","--split","--records",ok=False)
run("--regex","x","--split","--replace","",ok=False)
run("--regex","x","--split",data="\0"*12000,ok=False)
run("--transform",'[{"op":"regex_replace","pattern":"x"}]',data="x",ok=False)
messages.extend([
    dict(id=4, method="tools/call",params=dict(name="regex_test",arguments=dict(
        request=json.dumps(dict(text=source,pattern="[,;]",split=True))))),
    dict(id=5, method="tools/call",params=dict(name="data_pipeline",arguments=dict(
        text=source,steps=json.dumps(pipeline))))])
out = subprocess.check_output([binary,"--mcp","--allow","regex_test,data_pipeline"],text=True,
    input="".join(json.dumps(dict(jsonrpc="2.0",**m))+"\n" for m in messages),timeout=12)
answers = {m["id"]:m["result"] for m in map(json.loads,out.splitlines())}
assert answers[2]["structuredContent"]["records"] == records
assert not answers[3]["isError"], answers[3]
import csv
rows = list(csv.DictReader(answers[3]["structuredContent"]["text"].splitlines()))
assert rows == records, rows
print("跨頁擷取、空值、前導零、JSON 上限與 MCP 轉 CSV 通過")
assert answers[4]["structuredContent"]["parts"] == ["","甲 = 1","","乙=2",""]
assert json.loads(answers[5]["structuredContent"]["text"]) == parts
print("正規表示式切分、取代、跨頁空欄與 MCP 串接通過")

# 行模式的座標是原文的 Unicode 純量位置，前後文只出現在完整預覽。
log = "😀\r\nERROR a\rnear\nerror b\n\nother\nend"
query = dict(pattern="^error", text=log, flags="i", lines="keep", context=1)
filtered = run("--regex", "^error", "--flags", "i", "--lines", "keep", "--context", "1", data=log)
assert filtered == run("--regex-ui",data=json.dumps(query))
assert filtered == run("--local-tool","regex_test",json.dumps(dict(request=json.dumps(query))))
assert filtered["count"] == 2 and filtered["preview"] == log.split("other")[0]
assert [m["line"] for m in filtered["matches"]] == [2,4]
assert filtered["matches"][0]["spans"] == [[3,10]]
assert run("--regex","error","--flags","i","--lines","exclude",data=log)["preview"] == "😀\r\nnear\n\nother\nend"
assert run("--regex","^$","--lines","keep",data="\r\n\nX\r")["preview"] == "\r\n\n"
assert run("--regex","^$","--lines","keep",data="")["count"] == 0
assert run("--regex","x.*y","--flags","s","--lines","keep",data="x\ny")["count"] == 0
assert run("--regex","z","--lines","exclude",data="x\ny")["preview"] == "x\ny"
for options in (["--lines","exclude","--context","1"],["--lines","keep","--context","21"],
                ["--lines","other"],["--lines","keep","--split"],["--context","1"],
                ["--lines","keep","--offset","1"],["--lines","keep","--lines","exclude"]):
    run("--regex","x",*options,ok=False)
source = "".join("row%d%s\n"%(i,"!" if i%9==0 else "") for i in range(400))
for n in [0,1,4,5,20]:
    rows = source.splitlines(keepends=True)
    want = "".join(s for i,s in enumerate(rows) if any("!" in v for v in rows[max(0,i-n):i+n+1]))
    out = run("--regex","!","--lines","keep","--context",str(n),"--offset","40",data=source)
    assert out["preview"] == want and out["count"] == 45 and out["matches"][0]["line"] == 361
for before, after in [(0,2),(2,0),(3,5),(7,4),(20,0),(0,20)]:
    want = "".join(row for i,row in enumerate(rows)
                   if any(hit-before <= i <= hit+after for hit in range(0,len(rows),9)))
    out = run("--regex","!","--lines","keep","--before-context",str(before),
              "--context","1","--after-context",str(after),"--offset","40",data=source)
    assert out["preview"] == want and out["matches"][0]["line"] == 361
    numbered = run("--regex","!","--lines","keep","--before-context",str(before),
                   "--after-context",str(after),"--line-numbers","--offset","40",data=source)
    expected = "".join(str(i+1)+(":" if "!" in row else "-")+row for i,row in enumerate(rows)
                       if any(hit-before <= i <= hit+after for hit in range(0,len(rows),9)))
    assert numbered == dict(out,preview=expected)
run("--regex","x","--line-numbers",data=log,ok=False)
run("--regex","x","--lines","keep","--line-numbers","--line-numbers",data=log,ok=False)
run("--regex","^$","--lines","keep","--line-numbers",data="\n"*32768,ok=False)
assert run("--regex","^error","--flags","i","--lines","exclude","--line-numbers",data=log)["preview"]=="1:😀\r\n3:near\n5:\n6:other\n7:end"
for bad in (["--lines","keep","--after-context","21"], ["--lines","keep","--before-context","-1"],
            ["--lines","exclude","--after-context","1"], ["--before-context","1"]):
    run("--regex","!",*bad,data=source,ok=False)
query["before_context"] = 0
filtered = run("--regex","^error","--flags","i","--lines","keep","--context","1","--before-context","0",data=log)
assert filtered["preview"] == "ERROR a\rnear\nerror b\n\n"
assert run("--regex-ui",data=json.dumps(query)) == filtered
empty_lines = run("--regex","^$","--lines","keep",data="\n"*32768)
assert empty_lines["count"] == 32768 and len(empty_lines["matches"]) == 40
steps = [dict(op="regex_lines",pattern="^error",flags="i",lines="keep",after_context=1),
         dict(op="regex_records",pattern=r"error (?P<code>\w+)",flags="i")]
assert run("--transform",json.dumps(steps),data=log) == [{"code":"a"},{"code":"b"}]
print("逐行篩選、前後文合併、混合換行、32 KiB 空行、擷取串接通過")
calls = [
    dict(id=1,method="initialize",params=dict(protocolVersion="2025-11-25")),
    dict(method="notifications/initialized"),
    dict(id=2,method="tools/call",params=dict(name="regex_test",arguments=dict(request=json.dumps(query)))),
    dict(id=3,method="tools/call",params=dict(name="data_pipeline",arguments=dict(text=log,steps=json.dumps(steps)))),
    dict(id=4,method="tools/call",params=dict(name="data_pipeline",arguments=dict(text=log,steps=json.dumps(steps[:1])))),
]
wire = "".join(json.dumps(dict(jsonrpc="2.0",**m))+"\n" for m in calls)
out = subprocess.check_output([binary,"--mcp","--allow","regex_test,data_pipeline"],text=True,input=wire,timeout=12)
answers = {m["id"]:m["result"] for m in map(json.loads,out.splitlines())}
assert answers[2]["structuredContent"] == filtered
assert answers[4]["structuredContent"]["text"] == filtered["preview"]
assert json.loads(answers[3]["structuredContent"]["text"]) == [{"code":"a"},{"code":"b"}]
query.update(line_numbers=True,before_context=1)
numbered = run("--regex","^error","--flags","i","--lines","keep","--context","1","--line-numbers",data=log)
assert numbered["preview"]=="1-😀\r\n2:ERROR a\r3-near\n4:error b\n5-\n"
assert run("--regex-ui",data=json.dumps(query))==numbered
calls[2]["params"]["arguments"]["request"]=json.dumps(query)
calls[4]["params"]["arguments"]["steps"]=json.dumps([dict(steps[0],line_numbers=True,before_context=1)])
wire = "".join(json.dumps(dict(jsonrpc="2.0",**m))+"\n" for m in calls)
out = subprocess.check_output([binary,"--mcp","--allow","regex_test,data_pipeline"],text=True,input=wire,timeout=12)
answers = {m["id"]:m["result"] for m in map(json.loads,out.splitlines())}
assert answers[2]["structuredContent"]==numbered
assert answers[4]["structuredContent"]["text"]==numbered["preview"]
print("MCP 直接篩行及資料管線擷取通過")

plain = dict(pattern="C++",flags="il",replacement="$1 $$",text="😀C++|c++|C")
literal = run("--regex","C++","--flags","il","--replace","$1 $$",data=plain["text"])
assert literal["preview"]=="😀$1 $$|$1 $$|C" and literal["matches"][0]["spans"]==[[1,4]]
assert run("--regex-ui",data=json.dumps(plain))==literal
assert run("--regex","[","--flags","l","--split",data="[甲[乙")["parts"]==["","甲","乙"]
assert run("--regex",".","--flags","l","--format","<$0>",data="A.B")["preview"]=="<.>"
assert run("--regex","$","--flags","l","--replace","$0","--only","2",data="$$")["preview"]=="$$0"
calls[2]["params"]["arguments"]["request"]=json.dumps(plain)
calls[3]["params"]["arguments"]=dict(text=plain["text"],steps=json.dumps([
    dict(op="regex_replace",pattern="C++",flags="il",replacement="$1 $$"),
    dict(op="regex_split",pattern="|",flags="l")]))
wire="".join(json.dumps(dict(jsonrpc="2.0",**m))+"\n" for m in calls[:4])
out=subprocess.check_output([binary,"--mcp","--allow","regex_test,data_pipeline"],text=True,input=wire,timeout=12)
answers={m["id"]:m["result"] for m in map(json.loads,out.splitlines())}
assert answers[2]["structuredContent"]==literal
assert json.loads(answers[3]["structuredContent"]["text"])==literal["preview"].split("|")
print("純文字模式、取代保留錢號、Unicode 座標及 MCP 管線通過")

partial = dict(request, only="2")
selected = run("--regex", request["pattern"], "--replace", request["replacement"], "--only", "2", data=request["text"])
assert selected["preview"] == "😀甲=23\n乙: 5"
assert selected["selected_count"] == 1 and [m["selected"] for m in selected["matches"]] == [False, True]
assert run("--local-tool","regex_test",json.dumps(dict(request=json.dumps(partial)))) == selected
page = run("--regex","X","--replace","y","--only","42, 2, 40-42,2","--offset","40", data="X"*43)
assert page["preview"] == "Xy" + "X"*37 + "yyyX"
assert page["selected_count"] == 4 and [m["selected"] for m in page["matches"]] == [True,True,False]
assert run("--regex","^|$","--replace","!","--only","2",data="😀")["preview"] == "😀!"
for bad in ["", "0", "3", "1,", "2-1", "-1", "1-2049", "a", "1-2-3", None, 2]:
    run("--regex", data=json.dumps(dict(request,only=bad)),ok=False)
run("--regex","x","--only","1","--split",data="x",ok=False)
for deferred in (False,True):
    params = dict(name="regex_test", arguments=dict(request=json.dumps(partial)))
    if deferred:
        params=dict(name="agenticos.call",arguments=dict(params,steps=[
            dict(op="select",pointer="/preview"),
            dict(op="regex_replace",pattern="[0-9]+",replacement="*",only="1")]))
    wire = "".join(json.dumps(dict(jsonrpc="2.0",**msg))+"\n" for msg in [
        dict(id=1,method="initialize",params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"),dict(id=2,method="tools/call",params=params)])
    out=subprocess.check_output([binary,"--mcp","--allow","regex_test"]+(["--defer-tools"] if deferred else []),text=True,input=wire,timeout=12)
    result=json.loads(out.splitlines()[-1])["result"]
    assert not result["isError"],result
    content=result["structuredContent"]
    assert content["text"]=="😀甲=*\n乙: 5" if deferred else content==selected
print("指定筆次取代、跨頁、無效範圍與 MCP 串接通過")

# 直接輸出 CSV 應按捕獲順序，不按欄名排序。跨頁也必須包含完整結果。
pattern = r'(?P<z>[^=;]+)=(?P<a>[0-9]+)(!)?;'
sample = '甲,"乙=007!;多\n行=8;' + 'X=0;' * 40
expected = 'z,a,$3\n"甲,""乙",007,!\n"多\n行",8,' + '\nX,0,' * 40
result = run("--regex", pattern, "--csv", "--offset", "40", data=sample)
assert result["count"] == 42 and len(result["matches"]) == 2 and result["preview"] == expected
assert run("--regex","x","--csv",data="")["preview"] == "$0"
assert run("--regex","(x)?a","--csv",data="a")["preview"] == '$1\n""'
for other in ["--split","--records"]:
    run("--regex","x","--csv",other,data="x",ok=False)
run("--regex","((.+))","--csv",data='"'*17000,ok=False)
steps = [dict(op="regex_csv",pattern=pattern), dict(op="table",action="convert",**{"from":"csv"},to="json")]
table = run("--transform", json.dumps(steps), data=sample)
assert table[:3] == [["z","a","$3"],['甲,"乙',"007","!"],["多\n行","8",""]] and len(table)==43
for deferred in (False,True):
    req = dict(pattern=pattern,text=sample,csv=True)
    params = dict(name="regex_test",arguments=dict(request=json.dumps(req)))
    if deferred:
        params=dict(name="agenticos.call",arguments=dict(params,steps=[
            dict(op="select",pointer="/preview"),steps[1]]))
    wire = "".join(json.dumps(dict(jsonrpc="2.0",**msg))+"\n" for msg in [
        dict(id=1,method="initialize",params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"),dict(id=2,method="tools/call",params=params)])
    out=subprocess.check_output([binary,"--mcp","--allow","regex_test"]+(["--defer-tools"] if deferred else []),text=True,input=wire,timeout=12)
    reply=json.loads(out.splitlines()[-1])["result"]
    assert not reply["isError"],reply
    content=reply["structuredContent"]
    assert json.loads(content["text"])==table if deferred else content["preview"]==expected
print("CSV 群組順序、跨頁、引號、換行、缺值和 MCP 表格串接通過")
# 讓 Agent 直接將前一步的文字轉成 CSV。
params = dict(name="agenticos.call",arguments=dict(name="regex_test",
    arguments=dict(request=json.dumps(dict(text=sample,pattern=";",replacement=";"))),
    steps=[dict(op="select",pointer="/preview"),steps[0]]))
wire = "".join(json.dumps(dict(jsonrpc="2.0",**msg))+"\n" for msg in [
    dict(id=1,method="initialize",params=dict(protocolVersion="2025-11-25")),
    dict(method="notifications/initialized"),dict(id=2,method="tools/call",params=params)])
out=subprocess.check_output([binary,"--mcp","--allow","regex_test","--defer-tools"],text=True,input=wire,timeout=12)
reply=json.loads(out.splitlines()[-1])["result"]
assert not reply["isError"] and reply["structuredContent"]["text"] == expected, reply
print("Agent 直接以 regex_csv 轉換前一步結果通過")

# 跨頁統計必須依全文首次出現順序處理同票，保留未參與及空群組的差異。
pattern = r"status=(?P<code>\w+)"
sample = "status=乙 status=甲 " + "status=OK " * 41
expected = [dict(value="OK", count=41),dict(value="乙",count=1),dict(value="甲",count=1)]
for key, offset in (("code",0),("1",40)):
    result = run("--regex",pattern,"--frequency",key,"--offset",str(offset),data=sample)
    assert result["count"] == 43 and result["frequencies"] == expected
    assert len(result["matches"]) == (3 if offset else 40)
assert run("--regex","x","--frequency","0",data="")["frequencies"] == []
assert run("--regex","(a*)b|c","--frequency","1",data="bcc")["frequencies"] == [
    dict(value=None,count=2),dict(value="",count=1)]
for other in ("--records","--csv","--split"):
    run("--regex","x","--frequency","0",other,data="x",ok=False)
for key in ("","-1","2","bad"):
    run("--regex","(x)","--frequency",key,data="",ok=False)
run("--regex","x","--frequency","0",data="x"*2049,ok=False)
run("--regex",r"\w+","--frequency","0",data=" ".join(f"{i:014d}" for i in range(2048)),ok=False)
steps = [dict(op="regex_frequency",pattern=pattern,group="code")]
assert run("--transform",json.dumps(steps),data=sample) == expected
for mode,field,expected in [
    ("frequency","frequencies",expected),
    ("values","values",["乙","甲"]+["OK"]*41),
    ("unique","values",["乙","甲","OK"]),
]:
    steps = [dict(op="regex_"+mode,pattern=pattern,group="code")]
    assert run("--transform",json.dumps(steps),data=sample)==expected
    assert run("--regex",pattern,"--"+mode,"1","--offset","40",data=sample)[field]==expected
    for deferred in (False,True):
        req = dict(text=sample,pattern=pattern,**{mode:"code"})
        if deferred:
            req = dict(text=sample,pattern="status=",replacement="status=")
        params = dict(name="regex_test",arguments=dict(request=json.dumps(req)))
        if deferred:
            params = dict(name="agenticos.call",arguments=dict(params,steps=[dict(op="select",pointer="/preview"),*steps]))
        wire = "".join(json.dumps(dict(jsonrpc="2.0",**msg))+"\n" for msg in [
            dict(id=1,method="initialize",params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized"),dict(id=2,method="tools/call",params=params)])
        out=subprocess.check_output([binary,"--mcp","--allow","regex_test"]+(["--defer-tools"] if deferred else []),text=True,input=wire,timeout=12)
        reply=json.loads(out.splitlines()[-1])["result"]
        assert not reply["isError"],reply
        content=reply["structuredContent"]
        assert (json.loads(content["text"]) if deferred else content[field]) == expected
print("群組次數統計、分頁、同票、空群組、上限及 MCP 串接通過")

assert run("--regex","(a*)b|c","--values","1",data="bcc")["values"] == ["",None,None]
assert run("--regex","(a*)b|c","--unique","1",data="bcc")["values"] == ["",None]
assert run("--regex","x","--unique","0",data="")["values"] == []
assert run("--regex","x","--unique","0","--flags","i",data="Xxx")["values"] == ["X","x"]
run("--regex","x","--values","0","--unique","0",data="x",ok=False)
run("--regex","x","--unique","missing",data="",ok=False)
run("--regex",".+","--values","0",data="\x01"*12000,ok=False)
print("群組取值、依序去重、空字串、未參與群組、直連和延後 MCP 通過")

# 擷取範本只組合匹配內容，每頁均回傳整份輸出。
pattern = r"(?P<label>甲|乙)=(\d+)"
source = "忽略 甲=23 以及 乙=5。"
template = "$2 · ${label} $$"
formatted = "23 · 甲 $\n5 · 乙 $"
params = dict(pattern=pattern, text=source, format=template)
data = run("--regex", pattern, "--format", template, data=source)
assert data["preview"] == formatted
assert run("--regex-ui", data=json.dumps(params)) == data
assert run("--regex", pattern, "--format", template, "--offset", "40", data=source*21)["preview"] == "\n".join([formatted]*21)
assert run("--regex", "(a)?b", "--format", "$1", data="b ab b")["preview"] == "\na\n"
assert run("--regex", "a", "--format", "$0", data="b")["preview"] == ""
for extra in [["--only","1"], ["--replace","a"], ["--records"], ["--format","$0"]]:
    run("--regex","a","--format","$0",*extra,data="a",ok=False)
for bad in ["","a"*513,"$0"*3]:
    run("--regex","a+","--format",bad,data="a"*30000,ok=False)
steps = [dict(op="regex_format",pattern=pattern,template=template)]
assert subprocess.check_output([binary,"--transform",json.dumps(steps)],input=source,text=True).rstrip("\n")==formatted
for deferred in (False,True):
    call = dict(name="regex_test",arguments=dict(request=json.dumps(params)))
    if deferred:
        call = dict(name="agenticos.call",arguments=dict(call,steps=[
            dict(op="select",pointer="/preview"),
            dict(op="regex_format",pattern=r"(\d+) · (.)",template="$2=$1")]))
    wire = "".join(json.dumps(dict(jsonrpc="2.0",**msg))+"\n" for msg in [
        dict(id=1,method="initialize",params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"),dict(id=2,method="tools/call",params=call)])
    out = subprocess.check_output([binary,"--mcp","--allow","regex_test"]+(["--defer-tools"] if deferred else []),text=True,input=wire,timeout=12)
    result = json.loads(out.splitlines()[-1])["result"]
    assert not result["isError"],result
    content = result["structuredContent"]
    assert content["text"]=="甲=23\n乙=5" if deferred else content==data
print("範本擷取、跨頁、空值、長度上限與 MCP 轉換通過")
