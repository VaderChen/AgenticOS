"""比對離線工具的正式呼叫、數值預檢及跨工具版面範本。"""
import json
import subprocess
import sys

binary = sys.argv[1]
layout = dict(source="4032x3024", target="1920x1080", anchor="center", paper="297x210", ppi="300")
tools = {
    "image_size_calc": dict(source=layout["source"], target=layout["target"], anchor="center"),
    "image_print_size": dict(source=layout["source"], paper=layout["paper"], ppi="300"),
    "subnet_calc": dict(query="2001:db8::/32 2001:db8::/48"),
    "permission_compare": dict(before="644", after="u+x"),
    "permission_mode": dict(mode="0755"),
    "permission_umask": dict(mask="027"),
    "permission_apply_umask": dict(mode="0666", mask="027"),
    "color_contrast": dict(foreground="#123", background="#fff"),
    "workday_calc": dict(request='{"start":"2024-03-01","offset":-2}'),
}
policy = ["--allow", ",".join(tools)]
secret = "預檢內容不可回傳"


def run(*args, data="", ok=True):
    result = subprocess.run([binary, *args], input=data, text=True, capture_output=True, timeout=20)
    assert (result.returncode == 0) == ok, (args, result.stderr)
    return result.stdout


def local(*args, **kwargs):
    return run("--local-tool", *args, *policy, **kwargs)


calls = [dict(name=k, arguments=v) for k, v in tools.items()]
invalid = [dict(name=k, arguments={**v, next(iter(v)): secret}) for k, v in tools.items()]
invalid[-1]["arguments"]["request"] = json.dumps(dict(start=secret, offset=-2))
reports = []
for batch, ok in [(calls, True), (invalid, False)]:
    params = dict(check_values=True, calls=batch)
    out = local("--check-batch", "--strict", data=json.dumps(params), ok=ok)
    assert secret not in out
    report = json.loads(out)
    assert report["schema_valid"] and not report["dispatched"]
    assert report["value_summary"]["all_valid"] == ok
    assert all(r["value_check"]["status"] == ("valid" if ok else "invalid_input") for r in report["results"])
    reports.append((params, report))

for k, v in tools.items():
    assert json.loads(run("--local-tool", k, json.dumps(v)))

for deferred in (False, True):
    messages = [dict(id=0, method="initialize", params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized")]
    for i, (params, _) in enumerate(reports, 1):
        messages.append(dict(id=i, method="agenticos/checkTools", params=params))
    messages.append(dict(id=3, method="prompts/get", params=dict(name="image-layout", arguments=layout)))
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg))+"\n" for msg in messages)
    out = run("--mcp", *policy, *(["--defer-tools"] if deferred else []), data=wire)
    assert secret not in out
    replies = {row["id"]: row["result"] for row in map(json.loads, out.splitlines())}
    for i, (_, report) in enumerate(reports, 1):
        assert replies[i] == report
    plan = json.loads(replies[3]["messages"][0]["content"]["text"].splitlines()[-1])
    assert plan == [dict(name="agenticos.call", arguments=c) if deferred else c for c in calls[:2]]

assert not json.loads(local("--check-prompt", "image-layout", "-", data=json.dumps(layout)))["dispatched"]
result = json.loads(local("--run-prompt", "image-layout", "-", data=json.dumps(layout)))
slide, paper = [r["result"] for r in result["results"]]
assert slide["fit_in_target"]["x"] == 240 and slide["crop_in_source"]["y"] == 378
assert paper["fill"]["ppi"] == 344 and paper["fit"]["ppi"] == 365
for mode in ("--prompt", "--check-prompt", "--run-prompt"):
    for options, payload in [([], dict(layout, ppi="0")), (["--deny", "image_print_size"], layout)]:
        assert not local(mode, "image-layout", "-", *options, data=json.dumps(payload), ok=False)
print("九項工具預檢、錯誤隔離、MCP 直接與延遲模式、投影片與列印範本通過")
