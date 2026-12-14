"""核對 RFC 9562 時間欄位、Unix 紀元前後與按需 MCP 回應。"""
from datetime import datetime, timedelta
import json
from random import Random
import subprocess
import sys
from uuid import UUID


def check(binary, deferred):
    rng = Random(9562)
    ticks = [0, 1, 4095, 4096, 2**32 - 1, 2**32, 2**48 - 1, 2**48, 2**60 - 1]
    ticks.extend(122192928000000000 + n for n in (-10001, -1, 0, 1, 9999, 10000))
    ticks.extend(rng.randrange(2**60) for _ in range(50))
    messages = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized")]
    cases = {}
    for n in ticks:
        tail = rng.getrandbits(62) | (2 << 62)
        v1 = UUID(fields=(n & 0xffffffff, (n >> 32) & 0xffff, (n >> 48) | 0x1000,
                          tail >> 56, (tail >> 48) & 255, tail & (2**48 - 1)))
        v6 = UUID(hex=f"{n >> 12:012x}6{n & 4095:03x}{tail:016x}")
        assert v1.time == n
        stamp = datetime(1582, 10, 15) + timedelta(microseconds=n // 10)
        utc = stamp.isoformat(timespec="microseconds") + str(n % 10) + "Z"
        for original, converted in [(v1, v6), (v6, v1)]:
            key = len(messages)
            call = dict(name="uuid_inspect", arguments=dict(text=str(original)))
            if deferred:
                call = dict(name="agenticos.call", arguments=call)
            messages.append(dict(id=key, method="tools/call", params=call))
            cases[key] = (original, converted, utc, n)
    command = [binary, "--mcp", "--allow", "uuid_inspect"]
    if deferred:
        command.append("--defer-tools")
    # 每批保留佇列餘裕，避免觸發伺服器的 64 筆待處理上限。
    for start in range(2, len(messages), 32):
        batch = messages[:2] + messages[start:start + 32]
        raw = "".join(json.dumps(dict(jsonrpc="2.0", **m)) + "\n" for m in batch)
        replies = subprocess.check_output(command, text=True, input=raw, timeout=40)
        for reply in map(json.loads, replies.splitlines()):
            if reply.get("id") == 1:
                continue
            original, converted, utc, n = cases.pop(reply["id"])
            assert "result" in reply, reply
            got = reply["result"]["structuredContent"]
            assert got["standard"] == str(original)
            assert got["utc"] == utc and got["gregorian_100ns"] == str(n)
            assert got["milliseconds"] == (n - 122192928000000000) // 10000
            assert got[f"converted_v{converted.version}"] == str(converted)
    assert not cases
    print("按需" if deferred else "直接", len(ticks) * 2, "筆 UUID 時間與雙向重排通過")


if __name__ == "__main__":
    for deferred in (False, True):
        check(sys.argv[1], deferred)
