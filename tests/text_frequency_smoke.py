"""用獨立計數器核對 CLI、直接及按需 MCP 的排行和錯誤回覆。"""
from collections import Counter
import json
import subprocess
import sys

binary = sys.argv[1]
tool = "text_frequency"
cases = []
for text in ["", "甲 乙 甲\r\n\u0085甲 乙 甲 \r \nA a A\t🌏🌏",
             " ".join(map(str, range(500)))+" 455 488 455",
             "字"*81+"乙\n"+"字"*81+"甲", "a"*32768]:
    for mode, units in [
        ("characters", (c for c in text if not c.isspace())),
        ("words", text.split()),
        ("lines", (s.strip() for s in text.replace("\r", "\n").split("\n") if s.strip())),
    ]:
        counts = Counter(units)
        expected = dict(total=sum(counts.values()), distinct=len(counts),
                        items=[dict(text=t[:80], count=n, truncated=len(t)>80)
                               for t, n in counts.most_common(10)])
        args = dict(text=text, mode=mode)
        value = subprocess.check_output([binary, "--local-tool", tool], text=True,
                                        input=json.dumps(args), timeout=10)
        assert json.loads(value) == expected
        cases.append((args, expected))
cases.extend([(dict(text="a"*32769, mode="words"), None), (dict(text="a", mode="unknown"), None)])
for deferred in (False, True):
    msgs = [dict(id=0, method="initialize", params=dict(protocolVersion="2025-11-25")),
            dict(method="notifications/initialized")]
    for i, (args, _) in enumerate(cases, 1):
        params = dict(name=tool, arguments=args)
        if deferred:
            params = dict(name="agenticos.call", arguments=params)
        msgs.append(dict(id=i, method="tools/call", params=params))
    payload = "".join(json.dumps(dict(jsonrpc="2.0", **m))+"\n" for m in msgs)
    command = [binary, "--mcp", "--allow", tool, "--parallel-queries"]
    if deferred:
        command.append("--defer-tools")
    result = subprocess.check_output(command, text=True, input=payload, timeout=30)
    pending = dict(enumerate((v for _, v in cases), 1))
    for line in result.splitlines():
        reply = json.loads(line)
        if reply["id"] == 0:
            continue
        expected = pending.pop(reply["id"])
        if expected is None:
            assert reply["result"]["isError"]
        else:
            assert reply["result"]["structuredContent"] == expected, reply
    assert not pending
print("字頻、詞頻、行頻、長度上限、並行與按需調用通過")
