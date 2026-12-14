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
for query in ("app:development.regex", "正規表示式", "regex", "regex tester", "regex lab",
              "regular expression", "正規表現テスト", "정규식 테스트"):
    hits = run("--find-tools", query, "--json")["matches"]
    assert hits and hits[0]["tool"]["name"] == "regex_test", (query, hits[:1])
for deferred in (False, True):
    params = dict(name="regex_test", arguments=args)
    if deferred:
        params["steps"] = [dict(op="select", pointer="/preview")]
        params = dict(name="agenticos.call", arguments=params)
    messages = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized"), dict(id=2, method="tools/call", params=params)]
    data = "".join(json.dumps(dict(jsonrpc="2.0", **r))+"\n" for r in messages)
    command = [binary, "--mcp", "--allow", "regex_test"] + (["--defer-tools"] if deferred else [])
    out = subprocess.check_output(command, text=True, input=data, timeout=12)
    result = json.loads(out.splitlines()[-1])["result"]
    assert not result["isError"], result
    content = result["structuredContent"]
    assert (content["text"] == expected["preview"]) if deferred else (content == expected)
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
out = subprocess.check_output([binary,"--mcp","--allow","regex_test,data_pipeline"],text=True,
    input="".join(json.dumps(dict(jsonrpc="2.0",**m))+"\n" for m in messages),timeout=12)
answers = {m["id"]:m["result"] for m in map(json.loads,out.splitlines())}
assert answers[2]["structuredContent"]["records"] == records
assert not answers[3]["isError"], answers[3]
import csv
rows = list(csv.DictReader(answers[3]["structuredContent"]["text"].splitlines()))
assert rows == records, rows
print("跨頁擷取、空值、前導零、JSON 上限與 MCP 轉 CSV 通過")
