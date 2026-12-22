"""用隔離的 Codex App Server 列舉、呼叫本機 MCP。只建立暫時工作階段，不向模型送出提問。"""
import json
import os
from pathlib import Path
import queue
import shutil
import subprocess
import sys
import tempfile
import threading
import time


def invoke(binary, flags, tool, arguments, *, restrict=False):
    codex = shutil.which("codex")
    if not codex:
        raise SystemExit("找不到 codex，請使用有安裝 Codex CLI 的環境")
    with tempfile.TemporaryDirectory() as root:
        home = Path(root, "codex-home")
        home.mkdir()
        env = dict(os.environ, CODEX_HOME=str(home))
        # 直接準備該次連線的設定，不執行會改寫預設目錄的設定命令。
        (home / "config.toml").write_text(
            "[mcp_servers.agenticos]\ncommand = " + json.dumps(str(binary), ensure_ascii=False) +
            '\nargs = ' + json.dumps(flags, ensure_ascii=False) + '\n' +
            ('enabled_tools = ' + json.dumps([tool]) + '\n' if restrict else ''))
        print(subprocess.check_output([codex, "--version"], cwd=root, env=env, text=True).strip())
        with subprocess.Popen([codex, "app-server"], cwd=root, env=env,
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL) as proc:
            incoming = queue.Queue()

            def reader():
                try:
                    for line in proc.stdout:
                        incoming.put(json.loads(line))
                finally:
                    incoming.put(None)

            thread = threading.Thread(target=reader, daemon=True)
            thread.start()

            def send(method, params, number=None):
                body = dict(method=method, params=params)
                if number is not None:
                    body["id"] = number
                proc.stdin.write((json.dumps(body) + "\n").encode())
                proc.stdin.flush()
                if number is None:
                    return
                deadline = time.monotonic() + 30
                while True:
                    msg = incoming.get(timeout=max(0, deadline - time.monotonic()))
                    assert msg is not None, f"{method} 回覆前連線結束"
                    if msg.get("id") == number and "method" not in msg:
                        assert "error" not in msg, str(msg.get("error"))[:280]
                        return msg["result"]

            try:
                send("initialize", dict(clientInfo=dict(name="agenticos_local_smoke", version="1"),
                                        capabilities={"experimentalApi": True}), 1)
                send("initialized", {})
                session = send("thread/start", dict(cwd=root, approvalPolicy="never",
                                                    sandbox="read-only", ephemeral=True), 2)
                tid = session["thread"]["id"]
                inventory = send("mcpServerStatus/list", dict(threadId=tid, serverName="agenticos", detail="full"), 3)
                entry = next(server for server in inventory["data"] if server["name"] == "agenticos")
                assert set(entry["tools"]) == {tool}
                print(f"Codex 只列出指定的 {tool}")
                return send("mcpServer/tool/call", dict(server="agenticos", threadId=tid,
                                                        tool=tool, arguments=arguments), 4)
            finally:
                proc.stdin.close()
                try:
                    proc.wait(timeout=6)
                except subprocess.TimeoutExpired:
                    proc.terminate()
                    try:
                        proc.wait(timeout=3)
                    except subprocess.TimeoutExpired:
                        proc.kill()
                        proc.wait()
                thread.join(timeout=2)


def check(binary):
    runs = ["<testsuite><testcase name='cart'>" + part + "</testcase></testsuite>"
            for part in ["", "<error/>", ""]]
    value = json.dumps(dict(runs=runs))
    result = invoke(binary, ["--mcp", "--allow", "test_stability"], "test_stability", dict(request=value))
    direct = json.loads(subprocess.check_output([binary, "--test-stability", "-"], input=value,
                                                text=True, timeout=15))
    assert result["structuredContent"] == direct
    assert direct["summary"]["unstable"] == direct["summary"]["recovered"] == 1
    print("Codex App Server 與 CLI 核對三輪結果一致。未發出模型請求。")


def check_shared(binary):
    from flow_shared_smoke import quote, expected
    name = "desktop.calculate_flow"
    payload = json.dumps(quote(), ensure_ascii=False)
    flags = ["--mcp", "--allow", name + ",percentage_calc"]
    result = invoke(binary, flags, name, dict(request=payload), restrict=True)
    direct = json.loads(subprocess.check_output([binary, "--local-tool", "--calculate-flow"],
                                                input=payload, text=True, timeout=15))
    assert result["structuredContent"] == direct and direct["result"] == expected
    print("Codex App Server 僅公開流程入口，兩筆共用參數報價與 CLI 一致。未發出模型請求。")


if __name__ == "__main__":
    binary = Path(sys.argv[1]).resolve(strict=True)
    check(binary)
    check_shared(binary)
