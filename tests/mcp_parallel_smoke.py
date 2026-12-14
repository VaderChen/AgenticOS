"""每批送出 64 筆請求，以識別碼核對交錯的進度、結果與拒絕回覆。"""
import json
import os
import subprocess
import sys

binary = sys.argv[1]
for deferred in (False, True):
    args = [binary, "--mcp", "--parallel-queries", "--allow", "text_stats,calculate", "--deny", "calculate"]
    if deferred:
        args.append("--defer-tools")
    requests = [
        dict(id="init", method="initialize", params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"),
    ]
    expected = {}
    for i in range(64):
        rid = i // 2 if i % 2 else str(i // 2)
        token = f"t{i}"
        denied = i % 7 == 0
        target = (dict(name="calculate", arguments=dict(expression="1+1")) if denied
                  else dict(name="text_stats", arguments=dict(text="字" * i)))
        params = dict(name="agenticos.call", arguments=target) if deferred else target
        params["_meta"] = dict(progressToken=token)
        requests.append(dict(id=rid, method="tools/call", params=params))
        expected[rid] = (token, None if denied else i)
    payload = "".join(json.dumps(dict(jsonrpc="2.0", **r), ensure_ascii=False) + "\n" for r in requests)
    for slots in (1, 2, 3, 4, 4, 3, 2, 1, 4, 4):
        remaining = expected.copy()
        progress = {}
        env = dict(os.environ, AGENTICOS_MAX_PARALLEL_SAMPLES=str(slots))
        output = subprocess.check_output(args, text=True, input=payload, timeout=15, env=env)
        for line in output.splitlines():
            r = json.loads(line)
            if r.get("method") == "notifications/progress":
                p = r["params"]
                progress.setdefault(p["progressToken"], []).append(p["progress"])
            elif r["id"] == "init":
                assert "serverInfo" in r["result"]
            else:
                token, count = remaining.pop(r["id"])
                if count is None:
                    assert r["result"]["isError"] and token not in progress
                else:
                    assert r["result"]["structuredContent"]["characters"] == count, r
                    assert progress.pop(token) == [0, 1]
        assert not remaining and not progress
    print("按需" if deferred else "直接", "640 筆並行要求的識別碼、進度、拒絕與結果均相符")
