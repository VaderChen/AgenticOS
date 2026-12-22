"""以隔離設定比對 Provider Manager、直接 CLI、一般及按需 MCP 與官方 Agent 的查詢。"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def read(*args, data=None):
    return subprocess.check_output([sys.argv[1], *args], text=True, input=data, env=env, timeout=20)


def mcp(options, calls):
    requests = [
        dict(method="initialize", id=1, params=dict(protocolVersion="2025-06-18")),
        dict(method="notifications/initialized"),
        dict(method="tools/list", id=2, params={}),
    ]
    for name, arguments in calls:
        call = dict(name=name, arguments=arguments)
        if "--defer-tools" in options:
            call = dict(name="agenticos.call", arguments=call)
        requests.append(dict(method="tools/call", id=len(requests), params=call))
    data = "".join(json.dumps(dict(jsonrpc="2.0", **item))+"\n" for item in requests)
    return {row["id"]: row["result"] for row in map(json.loads, read("--mcp", *options, data=data).splitlines())}


def verify(provider=None, group=None):
    profile = json.loads(read("--provider-manager", "profile", "--json"))
    assert profile["configured"] is bool(provider)
    if provider:
        assert profile["group"] == group and profile["provider"] == provider
    for name in ("chat", "images"):
        for state in ("installed", "enabled"):
            assert isinstance(profile[f"local_{name}_{state}"], bool)
    assert isinstance(profile["image_models"], list)
    assert not profile["image_model"] or profile["image_model"] in profile["image_models"]
    assert "key" not in profile and "base" not in profile and "retained" not in profile
    assert "private-test-key" not in json.dumps(profile)
    name = "provider_profile"
    assert json.loads(read("--local-tool", name, "{}")) == profile
    for options in (["--allow", name], ["--allow", name, "--defer-tools"], ["--desktop-agent"]):
        result = mcp(options, [(name, {})])[3]
        assert not result["isError"] and result["structuredContent"] == profile


with tempfile.TemporaryDirectory() as temp:
    path = Path(temp, "provider.json")
    env = dict(os.environ, AGENTICOS_PROVIDER_FILE=str(path))
    harness = ("--provider-setup", "harness", "installed")
    assert read(*harness).strip() == "standard"
    read(*harness, "free-hand")
    assert read(*harness).strip() == "free-hand"
    assert "harness\tfree-hand" in read("--provider-setup", "inventory", "installed").splitlines()
    assert json.loads(read("--provider-manager", "profile", "--json"))["harness"] == "free-hand"
    verify()
    read(*harness, "standard")
    assert read(*harness).strip() == "standard" and not path.exists()
    path.touch(mode=0o600)
    for provider, model, client in (("codex", "OpenAI Codex", "codex"),
                                    ("claudecode", "Claude Code", "claude"),
                                    ("antigravity", "Google Antigravity", "agy")):
        path.write_text(json.dumps(dict(provider=provider, base="agenticos://"+client, model=model, key="")))
        verify(provider, "account")
    path.write_text(json.dumps(dict(provider="custom", base="https://example.invalid/v1",
                                    model="test", key="private-test-key")))
    verify("custom", "key")
    calls = [("desktop.find_tools", {"query": "cli.provider_profile"}),
             ("desktop.local_time", {}), ("calculate", {"expression": "17*23"}),
             ("text_stats", {"text": "你好"}), ("desktop.open_app", {"id": "office.text-stats"}),
             ("provider_profile", {"key": "x"}),
             ("host_file_present", {"action":"open", "path":"/etc/passwd"}),
             ("host_file_present", {"action":"preview", "path":"/etc/passwd"}),
             ("local_image_generate", {"request":"{}"})]
    replies = mcp(["--desktop-agent"], calls)
    assert "provider_profile" in replies[1]["instructions"] or "desktop.find_tools" in replies[1]["instructions"]
    names = {tool["name"] for tool in replies[2]["tools"]}
    assert {"provider_profile", "desktop.find_tools", "calculate", "text_stats"} <= names
    if sys.platform == "linux":
        assert {"file_closed_tabs", "file_manager_tabs", "terminal_reopen_status"} <= names
        assert not names.intersection({"file_close_tab", "file_reopen_tab", "file_duplicate_tab",
                                       "file_focus_tab", "file_place_tab", "file_pin_tab"})
    for tool in replies[2]["tools"]:
        assert tool["annotations"]["readOnlyHint"] == (tool["name"] not in {"local_image_generate", "host_file_present", "terminal_open", "terminal_focus_tab", "terminal_place_tab"})
        if tool["name"] == "host_file_present":
            assert tool["inputSchema"]["properties"]["action"]["enum"] == ["preview"]
    if "gpu_status" in names:
        assert {"local_image_generate", "host_file_present"} <= names
    assert all(replies[i]["isError"] for i in (9,10,11))
    assert "desktop.open_app" not in names
    assert all(not replies[i]["isError"] for i in range(3, 7))
    assert replies[3]["structuredContent"]["matches"][0]["mcp_name"] == "provider_profile"
    assert "391" in replies[5]["content"][0]["text"]
    assert replies[7]["isError"] and replies[8]["isError"]
    print("供應商切換、CLI、三種 MCP、工具探索、時間、計算、中文及權限檢查通過。")
