"""以隔離快照核對對話、背景計畫用量與舊版存檔。"""
import json
from pathlib import Path
import subprocess
import sys
import tempfile


def smoke(executable, directory):
    key = "ab93a15d-9101-4526-8e1f-fd91d8bd0c71"
    secret = "這段對話內容不應出現在用量輸出"
    legacy = dict(input_tokens=30, cache=None, reported_rounds=1, rounds=1)
    thread = dict(ID="t", Title="用量測試", LastReplyUsage=legacy,
                  Messages=[dict(role="user", content=secret), dict(role="assistant", content="完成")])
    plan = dict(id=key, thread="t", goal="匯整工時", language="zh-TW", state="running",
                steps=[dict(title="明細", result=None)], model_usage=legacy,
                rounds=1, idle=0, generation=1, note="", autorun=True)
    path = directory / "desktop.json"

    def save():
        path.write_text(json.dumps(dict(Current="t", Language="zh-TW", Threads=[thread],
                                        Plans=[plan]), ensure_ascii=False), encoding="utf-8")

    def query(*flags):
        before = path.read_bytes()
        text = subprocess.check_output([executable, *flags, "--data-dir", directory],
                                       encoding="utf-8", timeout=10)
        assert secret not in text and before == path.read_bytes()
        return json.loads(text) if "--json" in flags else text

    save()
    old = query("--conversation-context", "--json")
    assert old["last_reply_usage"] == old["conversation_usage"] == legacy
    assert query("--plan-status", key, "--json")["model_usage"] == legacy

    last = dict(reported_rounds=1, output_tokens=0, reasoning_rounds=1,
                reasoning_base_tokens=0, reasoning_tokens=0)
    total = dict(reported_rounds=3, output_tokens=540, reasoning_rounds=2,
                 reasoning_base_tokens=420, reasoning_tokens=168)
    thread["LastReplyUsage"] = dict(legacy, output=last)
    thread["ConversationUsage"] = dict(legacy, reported_rounds=3, rounds=4, input_tokens=2600, output=total)
    plan["model_usage"] = dict(legacy, reported_rounds=1, rounds=2,
                               output=dict(last, reported_rounds=2, output_tokens=50))
    save()
    data = query("--conversation-context", "--json")
    assert data["conversation_usage"]["output"] == total
    assert data["last_reply_usage"]["output"] == last
    assert query("--plan-status", key, "--json")["model_usage"] == plan["model_usage"]
    text = query("--conversation-context")
    assert "本對話累計的輸出 token  540（3/4 回合）" in text
    assert "其中推理 token  168 / 420（2 個回合回報）" in text
    assert "最近回覆的輸出 token  0（1/1 回合）" in text
    print("舊版用量、最近回覆、對話累計、計畫隔離、零值、部分回報及唯讀檢查通過")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        smoke(sys.argv[1], Path(tmp))
