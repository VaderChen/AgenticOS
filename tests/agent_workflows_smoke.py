"""比較工作範本視窗與 MCP 預檢及執行，拒絕任意工具和未授權步驟。"""
import json
import subprocess
import sys

binary = sys.argv[1]
allow = ["--allow", "compare_lists"]
params = {"name": "list-reconciliation", "arguments": {"left": "甲\n乙", "right": "乙\n丙"}}


def invoke(args, data, fail=False):
    run = subprocess.run([binary, *args], input=data, capture_output=True, text=True, timeout=20)
    assert (run.returncode != 0) == fail, (args, run.stderr[:120])
    return run.stdout


def rpc(method, data, policy=allow):
    request = dict(jsonrpc="2.0", id=7, method=method, params=data)
    result = json.loads(invoke(["--local-tool", "--prompt-request", *policy], json.dumps(request)))
    assert result["id"] == 7 and result["jsonrpc"] == "2.0"
    return result


listing = rpc("prompts/list", {})["result"]["prompts"]
assert len(listing) == 1 and listing[0]["_meta"]["agenticos/tools"] == ["compare_lists"]
assert rpc("agenticos/findPrompts", {"query": "compare_lists"})["result"]["prompts"][0]["name"] == params["name"]
for label in ["development.agent-workflows", "Agent 工作範本"]:
    match = rpc("agenticos/findPrompts", {"query": "app:" + label})["result"]["prompts"]
    assert [item["name"] for item in match] == [params["name"]]
plan = rpc("prompts/get", params)["result"]["messages"]
assert len(plan) == 1 and "compare_lists" in plan[0]["content"]["text"]
check = rpc("agenticos/checkPrompt", params)["result"]
assert check["execution_state"] == "not_dispatched" and check["dispatched"] is False
result = rpc("agenticos/runPrompt", params)["result"]
assert result["results"][0]["result"]["different"] == 2
assert result == json.loads(invoke(["--local-tool", "--run-prompt", params["name"], "-", *allow],
                                   json.dumps(params["arguments"])))
assert "error" in rpc("agenticos/runPrompt", params, allow + ["--deny", "compare_lists"])
assert "error" in rpc("agenticos/runPrompt", dict(params, extra=True))
assert "error" in rpc("agenticos/checkPrompt", dict(params, arguments={"left": "測"*11000, "right": "乙"}))
for invalid in ['{"jsonrpc":"2.0","method":"tools/call","id":1,"params":{"name":"compare_lists"}}',
                '{"jsonrpc":"2.0","method":"prompts/list"}', '[]', '{',
                '{"jsonrpc":"2.0","method":"prompts/list","id":1}' + ' '*262144]:
    invoke(["--local-tool", "--prompt-request"], invalid, True)
catalog = rpc("prompts/list", {}, [])["result"]["prompts"]
assert all(p["_meta"]["agenticos/tools"] for p in catalog)
assert next(p for p in catalog if p["name"] == "log-review")["_meta"]["agenticos/tools"] == ["log_query"]*2
print("工作範本單次請求、標準輸入、只讀預檢和權限測試通過，本機可用", len(catalog))

if sys.platform == "linux":
    import os
    key = "memory-changes"
    tools = ["top_memory_changes", "memory_status"]
    policy = ["--allow", ",".join(tools)]
    request = {"name":key, "arguments":{}}
    entry = next(p for p in catalog if p["name"] == key)
    assert entry["_meta"]["agenticos/tools"] == tools
    for missing in tools:
        restricted = policy + ["--deny", missing]
        assert all(p["name"] != key for p in rpc("prompts/list", {}, restricted)["result"]["prompts"])
        assert "error" in rpc("agenticos/runPrompt", request, restricted)
    preflight = rpc("agenticos/checkPrompt", request, policy)["result"]
    assert preflight["tools"] == tools and not preflight["dispatched"]
    workflow = rpc("agenticos/runPrompt", request, policy)["result"]
    assert [r["name"] for r in workflow["results"]] == tools
    changes, ram = [json.loads(r["result"]["stdout"]) for r in workflow["results"]]
    assert changes["elapsed_ms"] >= 1000 and ram["total_bytes"] > 0
    if os.getenv("AOS_TEST_MEMORY_EXPORT"):
        print("MEMORY_FIXTURE", json.dumps(dict(entry=entry, workflow=workflow), ensure_ascii=False))
    print("記憶體範本的雙向權限排除、預檢和實際取樣通過")

    key = "process-io"
    tool = "rank_io_processes"
    policy = ["--allow", tool]
    entry = next(p for p in catalog if p["name"] == key)
    metrics = entry["_meta"]["agenticos/choices"]["metric"]
    assert len(set(metrics)) == 9 and entry["_meta"]["agenticos/tools"] == [tool]
    for metric in metrics:
        request = dict(name=key,arguments=dict(metric=metric))
        preflight = rpc("agenticos/checkPrompt", request, policy)["result"]
        assert preflight["tools"] == [tool] and not preflight["dispatched"]
    assert "error" in rpc("agenticos/checkPrompt",dict(name=key,arguments=dict(metric="invalid")),policy)
    restricted = policy + ["--deny",tool]
    assert all(p["name"] != key for p in rpc("prompts/list",{},restricted)["result"]["prompts"])
    assert "error" in rpc("agenticos/runPrompt",request,restricted)
    workflow = rpc("agenticos/runPrompt",request,policy)["result"]
    data = json.loads(workflow["results"][0]["result"]["stdout"])
    assert data["sort_by"] == metric and data["compared_processes"] > 0
    assert data["compared_rates"]["unit"] == "B/s"
    if os.getenv("AOS_TEST_MEMORY_EXPORT"):
        print("IO_FIXTURE",json.dumps(dict(entry=entry,workflow=workflow),ensure_ascii=False))
    print("程序讀寫排行九種指標、預檢、單次取樣、權限與無效指標拒絕通過")
