"""以同一份含表頭的資料驗證本機工具、批次預檢、CLI、MCP 及選用的 Codex App Server。"""
from pathlib import Path
import csv
import io
import json
import subprocess
import sys
import tempfile

from flow_shared_smoke import quote, expected, ref, entry

examples = Path(__file__).resolve().parents[1] / "apps/flow-studio/examples"
secret = "這筆輸入不可出現在失敗報告"


def save(value):
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def verify(binary, codex=False):
    def run(*args, data, ok=True):
        res = subprocess.run([binary, *args], timeout=30, capture_output=True, text=True,
                             input=data if isinstance(data, str) else save(data))
        assert (res.returncode == 0) == ok and secret not in res.stdout + res.stderr, (
            args, res.returncode, res.stderr[:170])
        return res.stdout

    def direct(request, *options, ok=True, plan=False):
        command = "--plan-flow" if plan else "--calculate-flow"
        return json.loads(run("--local-tool", command, *options, data=request, ok=ok))

    for title, fmt, tool, size in [("itinerary", "csv", "timestamp_zoned", 3),
                                   ("prices", "tsv", "percentage_calc", 3),
                                   ("log-times", "csv", "timestamp_convert", 4)]:
        template = examples / (title + ".json")
        raw = (examples / (title + "." + fmt)).read_text()
        plan = json.loads(template.read_text())
        request = dict(plan, inputs={plan["batch"]["pointer"][1:]: raw})
        options = ["--template", template, "--table", "--allow", tool]
        full = direct(request)
        preview = direct(request, plan=True)
        assert direct(raw, *options) == full
        brief_options = ["--template", template, "--table", "--failures-only", "--allow", tool]
        condensed = direct(raw, *brief_options)
        assert condensed == direct(dict(request, failures_only=True))
        assert condensed["result"] == [] and condensed["batch"]["omitted"] == size
        assert condensed["result_bytes"] == full["result_bytes"]
        assert direct(raw, *brief_options, plan=True)["batch"]["failures_only"]
        assert direct(raw, *options, plan=True) == preview
        assert full["batch"] == dict(rows=size, completed=size, columns=3, format=fmt)
        assert preview["max_calls"] == size and preview["batch"]["completed"] == 0
        assert "result" not in preview and "inputs" not in preview and preview["batch"]["format"] == fmt
        deny = direct(raw, *options, "--deny", tool, ok=False)
        assert deny["error"] == "unavailable" and "result" not in deny and deny["batch"]["phase"] == "preflight"
        if title == "itinerary":
            assert [r["result"]["當地時間"] for r in full["result"]] == [
                "2026-03-09T09:30:00.000+08:00", "2026-03-29T02:30:00.000+01:00",
                "2026-04-03T00:30:00.000+09:00"]
        elif title == "prices":
            assert [r["id"] for r in full["result"]] == ["001", "002", "003"]
            assert [r["result"]["調整後金額"] for r in full["result"]] == ["1080.00", "427.50", "1932.00"]
        else:
            assert [r["result"]["UTC"] for r in full["result"]] == [
                "2024-04-01T00:00:00.000Z", "2024-04-01T00:00:00.123Z",
                "2024-04-01T00:00:00.123456789Z", "2024-04-01T00:00:01.125Z"]
            assert all(r["result"]["ISO 週日期"] == "2024-W14-1" for r in full["result"])
        flags = ["--mcp", "--allow", entry + "," + tool]
        args = {"request": save(request)}
        for deferred in (False, True):
            options = flags + (["--defer-tools"] if deferred else [])
            target = dict(name=entry, arguments=args)
            if deferred:
                target = dict(name="agenticos.call", arguments=target)
            events = [dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
                      dict(method="notifications/initialized"),
                      dict(id=2, method="tools/call", params=target),
                      dict(id=3, method="agenticos/planFlow", params=request),
                      dict(id=4, method="agenticos/calculateFlow", params=request)]
            stream = "".join(save(dict(jsonrpc="2.0", **event)) + "\n" for event in events)
            responses = {r["id"]: r["result"] for r in map(json.loads, run(*options, data=stream).splitlines()) if "id" in r}
            batch = responses[1]["capabilities"]["experimental"]["agenticos/calculateFlow"]["batch"]
            assert batch["format"]["options"] == ["json", "csv", "tsv"]
            assert batch["format"]["table"]["maxColumns"] == 64
            assert responses[2]["structuredContent"] == full == responses[4] and responses[3] == preview
        if codex:
            from mcp_codex_interop_smoke import invoke
            result = invoke(binary, flags, entry, args, restrict=True)
            assert result["structuredContent"] == full and not result.get("isError")
            print("Codex App Server 與 CLI 一致", title)
    job = quote()
    job["batch"]["format"] = "csv"
    job["inputs"]["items"] = '\ufeffid,amount\r\n"A",100\r\n"B","250"\r\n'
    assert direct(job)["result"] == expected
    assert direct(dict(job, row_indices=[1]))["result"] == expected[1:]
    job["inputs"]["items"] = f"id,amount\nA,100\n{secret},abc"
    partial = direct(dict(job, continue_on_error=True), ok=False)
    assert partial["error"] == "batch_rows_failed" and partial["result"][0] == expected[0]
    assert partial["result"][1]["index"] == 1 and "id" not in partial["result"][1]
    audit = dict(job, continue_on_error=True, failures_only=True)
    failure = direct(audit, ok=False)
    assert failure["result"] == partial["result"][1:] and failure["batch"]["omitted"] == 1
    if codex:
        flags = ["--mcp", "--allow", entry + ",percentage_calc"]
        args = {"request": save(audit)}
        for deferred in (False, True):
            result = invoke(binary, flags + (["--defer-tools"] if deferred else []),
                            "agenticos.call" if deferred else entry,
                            dict(name=entry, arguments=args) if deferred else args, restrict=True)
            assert result["isError"] and result["structuredContent"] == failure
            assert json.loads(result["content"][0]["text"]) == failure and secret not in save(result)
        print("Codex App Server 直接及按需呼叫都只回傳失敗列並保留錯誤狀態")
    job["inputs"]["items"] = f"id,amount\nA,100\nA,{secret}"
    failed = direct(dict(job, row_indices=[0]), ok=False)
    assert failed["error"] == "duplicate_row_id" and failed["failed_row"] == 1 and not failed["batch"]["completed"]

    # 對照標準 CSV 寫入器與 JSON 陣列。欄名經過 JSON Pointer 跳脫，內容一律保持文字。
    data = [["x/y~", "文字"], ["01", '甲,"乙"\n第二行'], ["02", '="a"\t'], ["03", ""],
            ["04", "9007199254740993"], ["05", '{"calls":[{}]}']]
    template = dict(batch=dict(pointer="/a~1b~0", id="/x~1y~0"),
                    calls=[dict(name="text_stats", arguments=dict(text=ref("inputs", "/文字")))])
    def rows(text, fmt="csv"):
        return dict(template, inputs={"a/b~": text}, batch=dict(template["batch"], format=fmt))
    reference = direct(rows([dict(zip(data[0], row)) for row in data[1:]], "json"))
    for fmt, sep in (("csv", ","), ("tsv", "\t")):
        raw = io.StringIO()
        csv.writer(raw, delimiter=sep).writerows(data)
        report = direct(rows(raw.getvalue(), fmt))
        assert report["result"] == reference["result"]
        with tempfile.TemporaryDirectory() as folder:
            t = Path(folder, "表格.json")
            t.write_text(save(dict(template, batch=dict(template["batch"], format=fmt))))
            assert direct(raw.getvalue(), "--template", t, "--table") == report
            for wrong in [dict(format="json", pointer="/rows"), dict(format=fmt, pointer="/rows/data"),
                          dict(format=fmt, pointer="/rows", shared="/rate")]:
                t.write_text(save(dict(template, batch=wrong)))
                run("--local-tool", "--calculate-flow", "--template", t, "--table", data=raw.getvalue(), ok=False)
    too_many = ",".join(f"x{i}" for i in range(65))
    for bad in ["", "x", " ,文字\na,1", f"{secret},{secret}\na,2", "a,b\n1", "a,b\n1,2,3",
                'a,b\n1,"2', "x" * 65 + ",b\n1,2", too_many + "\n" + too_many,
                "a,b\n" + "1,2\n" * 17, 'x,y\n' + '0,' + 'x' * 65530]:
        run("--local-tool", "--plan-flow", data=rows(bad), ok=False)
    for fmt in (None, True, "CSV", "auto", [], {}):
        run("--local-tool", "--calculate-flow", data=rows("a,b\n1,2", fmt), ok=False)
    header = ["x/y~", "文字"] + [str(i) for i in range(62)]
    text = ",".join(header) + "\n" + "\n".join(str(i) + ",q" + "," * 62 for i in range(16))
    assert len(direct(rows(text))["result"]) == 16
    cron = dict(calls=[dict(name="timestamp_convert", arguments={"text": "-1", "from": "ns"})])
    assert direct(cron)["result"]["utc"] == "1969-12-31T23:59:59.999999999Z"
    print("行程、調價、欄位跳脫、文字精度、共用設定、選列、錯誤保密、16 筆與 64 欄邊界及兩種 MCP 通過")


if __name__ == "__main__":
    verify(Path(sys.argv[1]).resolve(strict=True), "--codex" in sys.argv[2:])
