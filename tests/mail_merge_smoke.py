"""用固定資料核對批次套版的 CLI、工具、工作範本與 MCP。"""
import json
import subprocess
import sys
import tempfile

tool = "mail_merge"
preview = "mail-merge-preview"
request = dict(data='\ufeff姓名\t編號\t備註\r\n小安\t001\t"甲""乙\n丙"\r\n{{編號}}\t002\tOK',
               template="{{ 姓名 }} / {{編號}} {{備註}}", format="tsv")
body = json.dumps(request, ensure_ascii=False)
with tempfile.TemporaryDirectory() as home:
    def run(args, text="", expect_error=False):
        result = subprocess.run([sys.argv[1], *args], input=text.encode(), capture_output=True,
                                env={"HOME": home, "PATH": "/usr/bin:/bin"}, timeout=20)
        if expect_error:
            assert result.returncode != 0 and not result.stdout and result.stderr, args
        else:
            assert not result.returncode, (args, result.stderr[:180])
            return json.loads(result.stdout.splitlines()[-1])

    cmd = ["--mail-merge", "-"]
    expected = dict(total=2, fields=["姓名", "編號", "備註"], blank_rows=0, offset=0,
                    next_offset=None, items=[dict(row=2, text='小安 / 001 甲"乙\n丙'),
                                             dict(row=3, text="{{編號}} / 002 OK")])
    assert run(cmd, body) == expected
    args = dict(request=body)
    assert run(["--local-tool", tool, "-"], json.dumps(args)) == expected
    prompt = run(["--local-tool", "--prompt", preview, "-"], json.dumps(args))
    plan = json.loads(prompt["messages"][0]["content"]["text"].splitlines()[-1])
    assert plan == [dict(name=tool, arguments=args)]
    for deferred in (False, True):
        params = plan[0]
        if deferred:
            params = dict(name="agenticos.call", arguments=params)
        requests = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                    dict(method="notifications/initialized"),
                    dict(id=2, method="tools/call", params=params)]
        stream = "".join(json.dumps(dict(jsonrpc="2.0", **r)) + "\n" for r in requests)
        options = ["--mcp", "--allow", tool] + (["--defer-tools"] if deferred else [])
        assert run(options, stream)["result"]["structuredContent"] == expected

    invalid = [dict(data="A,A\n1,2"), dict(data="A, A \n1,2"), dict(data='A\n"未結束'),
               dict(data="A\nx\n "), dict(data="A\nx\ny,z"), dict(template="{{A}} }}"),
               dict(limit=101), dict(offset=2), dict(unexpected=True), dict(template="{{B}}")]
    for changes in invalid:
        run(cmd, json.dumps({**dict(data="A\nx", template="{{A}}", limit=1), **changes}), True)
    result = run(cmd, json.dumps(dict(data="A\nx\n ", template="{{A}}", allow_empty=True, limit=1)))
    assert result["blank_rows"] == 1 and result["next_offset"] == 1
    expanded = dict(data="A\n"+("a"*1000+"\n")*8, template="{{A}}"*16)
    first = run(cmd, json.dumps(expanded))
    assert first["next_offset"] == 4
    last = run(cmd, json.dumps(dict(expanded, offset=first["next_offset"])))
    assert last["next_offset"] is None
    assert [i["row"] for i in first["items"] + last["items"]] == list(range(2, 10))
print("批次套版的 CLI、本機工具、工作範本、直接與按需 MCP、拒絕無效資料及跨頁輸出通過")
