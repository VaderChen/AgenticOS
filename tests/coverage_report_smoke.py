"""以實際 CLI、MCP 與工作流程驗證 LCOV。另可用 Xcode 的 llvm-cov 建立報告交叉核對。"""
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

binary = sys.argv[1]
tool = "coverage_report"
flag = "--coverage-report"


def encode(x):
    return json.dumps(x, ensure_ascii=False, separators=(",", ":"))


def run(*args, data="", fail=False):
    p = subprocess.run([binary, *args], input=data, text=True, capture_output=True, timeout=40)
    assert bool(p.returncode) == fail, (args[:2], p.stderr[:200])
    assert "私人測試資料" not in p.stdout + p.stderr
    return p.stdout


def trace(path, *hits):
    return f"SF:{path}\n" + "".join(f"DA:{hit}\n" for hit in hits) + "end_of_record\n"


def check(**kwargs):
    return json.loads(run(flag, "-", data=encode(kwargs)))


if sys.platform == "darwin" and shutil.which("xcrun"):
    with tempfile.TemporaryDirectory() as tmp:
        def command(*args, **options):
            return subprocess.check_output(["xcrun", *args], text=True, cwd=tmp, **options)

        Path(tmp, "source.c").write_text("""#include <stdio.h>
static int classify(int n) {
    if (n < 0)
        return -1;
    if (n > 0)
        return 1;
    return 0;
}
int main(int argc, char **argv) {
    printf("%d\\n", classify(argc > 1 ? 5 : -1));
    return 0;
}
""")
        command("clang", "-O0", "-fprofile-instr-generate", "-fcoverage-mapping", "source.c", "-o", "sample")
        totals = []
        for label, args in [("before", []), ("after", ["changed"])]:
            subprocess.check_call(["./sample", *args], cwd=tmp, stdout=subprocess.DEVNULL,
                                  env={"LLVM_PROFILE_FILE": label + ".profraw"})
            command("llvm-profdata", "merge", "-sparse", label + ".profraw", "-o", label + ".profdata")
            profile = "-instr-profile=" + label + ".profdata"
            text = command("llvm-cov", "export", "-format=lcov", profile, "./sample")
            Path(tmp, label + ".info").write_text(text)
            totals.append(json.loads(command("llvm-cov", "export", profile, "./sample"))["data"][0]["totals"]["lines"])
        report = json.loads(run(flag, "--current", tmp + "/after.info", "--baseline", tmp + "/before.info",
                                "--view", "lines", "--filter", "regressed", "--fail-on", "regression", fail=True))
        s = report["summary"]
        for prefix, total in zip(["baseline_", ""], totals):
            assert s[prefix + "total"] == total["count"] and s[prefix + "covered"] == total["covered"]
            assert abs(s[prefix + "percent"] - total["percent"]) < 0.0051
        assert [r["line"] for r in report["items"]] == [4]
        print("Clang 實測與 LLVM 一致，覆蓋率由", s["baseline_percent"], "升至", s["percent"], "仍指出第 4 行失去覆蓋")

before = trace("src/a.rs", "1,1", "2,0", "5,2,abc") + trace("removed", "8,1")
current = ("\ufeff# 合併兩份測試\nTN:私人測試資料\n" +
           trace("src/a.rs", "1,0", "2,0", "3,0", "5,0,def") +
           "TN:另一組\n" + trace("src/a.rs", "2,4", "2,3", "6,1") +
           trace("src/b.rs", "1,1")).replace("\n", "\r\n")
req = dict(current=current, baseline=before, minimum=51)
expected = check(**req)
s = expected["summary"]
assert s == dict(files=2, total=6, covered=3, uncovered=3, percent=50, baseline_total=4,
                 baseline_covered=3, baseline_percent=75, added=3, missing=1, new_uncovered=1,
                 regressed=1, gained=1, changed=1, below=True, minimum=51), s
assert expected["items"][0]["total"] == 0 and expected["items"][0]["percent"] is None
assert check(current=current, minimum=50)["summary"]["below"] is False
assert check(current=current)["summary"]["added"] == 0
for key, line in [("regressed", 1), ("gained", 2), ("new_uncovered", 3), ("missing", 8), ("changed", 5)]:
    result = check(**req, filter=key, view="lines")
    item, = result["items"]
    assert result["summary"] == s and item["line"] == line and item["change"] == key
    if key == "gained":
        assert item["hits"] == "7" and item["before_hits"] == "0"
    side = "before_record_line" if key == "missing" else "record_line"
    lines = (before if key == "missing" else current).splitlines()
    assert lines[item[side] - 1].startswith(f"DA:{line},")
assert check(**req, file="src/a.rs", view="lines", filter="uncovered")["matched"] == 3
assert check(**req, query="SRC/B")["items"][0]["path"] == "src/b.rs"
for key in ("below", "regression", "new-uncovered", "missing"):
    output = run(flag, "--fail-on", key, "-", data=encode(dict(req, query="no-results")), fail=True)
    assert json.loads(output)["summary"] == s and json.loads(output)["matched"] == 0
for invalid in ["", "SF:a\nDA:1,0", "DA:1,0\nend_of_record", trace("a", "1,-1"),
                trace("a", "0,1"), trace("a", "1,0,abc", "1,1,def"), trace("a", "1,1,xx,yy"),
                trace("a", "1,18446744073709551615", "1,1"), trace("a", "1,0\nLH:1"),
                trace("a", "1,1\nLF:0"), trace("a", "1,1\nTN:bad"), trace("a", "1,1\nSF:b")]:
    assert not run(flag, "-", data=encode(dict(current=invalid)), fail=True)
for invalid in [dict(minimum=101), dict(limit=0), dict(filter="gained"), dict(offset=100), dict(view="x"), dict(foo=True)]:
    assert not run(flag, "-", data=encode(dict(current=current, **invalid)), fail=True)
for args in [("--current", "-", "--baseline", "-"), ("--current", "-", "--fail-on", "regression"),
             ("--current", "-", "--current", "-"), ("--baseline", "-"), ("--current", "-", "--view", "x")]:
    assert not run(flag, *args, data=current, fail=True)
large = trace("big", *(f"{i},1" for i in range(1, 12001)))
assert not run(flag, "-", data=encode(dict(current=large)), fail=True)
page = json.loads(run(flag, "--current", "-", "--view", "lines", "--offset", "11998", data=large))
assert [x["line"] for x in page["items"]] == [11999, 12000]
long_paths = ["檔" * 380 + str(i) for i in range(30)]
offset, collected = 0, []
while offset is not None:
    page = check(current="".join(trace(p, "5,0") for p in long_paths), limit=30, offset=offset)
    assert len(encode(page).encode()) < 12288 and 0 < len(page["items"]) < 30
    collected.extend(x["path"] for x in page["items"])
    offset = page["next_offset"]
assert collected == sorted(long_paths)
print("重複資料、校驗碼、缺少與新增、總計、門檻、篩選、續查、大檔及錯誤輸入通過")
for query in ["測試覆蓋率","Code Coverage","コードカバレッジ","코드 커버리지","app:development.coverage-report"]:
    result=json.loads(run("--find-tools",query,"--json","--limit","1"))
    assert result["matches"][0]["tool"]["name"]==tool,query
args=dict(request=encode(req))
call=dict(name=tool,arguments=args)
assert json.loads(run("--local-tool",tool,data=encode(args)))==expected
for perm in ["--allow","--deny"]:
    msg=dict(jsonrpc="2.0",id=1,method="tools/call",params=call)
    result=json.loads(run("--local-tool","--analysis-request",perm,tool,data=encode(msg)))["result"]
    if perm=="--allow":
        assert result["structuredContent"]==expected
    else:
        assert result["isError"] and "structuredContent" not in result
for mode in [["--allow",tool],["--allow",tool,"--defer-tools"],["--desktop-agent"]]:
    params=dict(name="agenticos.call",arguments=call) if "--defer-tools" in mode else call
    wire=[dict(method="initialize",id=1,params=dict(protocolVersion="2025-11-25")),
          dict(method="notifications/initialized"),dict(method="tools/call",id=2,params=params)]
    reply=run("--mcp",*mode,data="".join(encode(dict(jsonrpc="2.0",**m))+"\n" for m in wire))
    assert json.loads(reply.splitlines()[-1])["result"]["structuredContent"]==expected
flow=dict(calls=[call],outputs={"失去覆蓋":{"from":0,"pointer":"/summary/regressed"}})
assert json.loads(run("--local-tool","--calculate-flow",data=encode(flow)))["result"]=={"失去覆蓋":1}
prompt=json.loads(run("--local-tool","--run-prompt","coverage-review","-","--allow",tool,data=encode(args)))
assert prompt["results"][0]["result"]==expected
print("四語搜尋、桌面授權、MCP、按需工具、桌面 Agent、流程和工作範本通過")
