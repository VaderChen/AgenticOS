"""在 Apple 的 ARM64 執行層測試原生工具通道及回覆隔離。"""
import json
import os
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time
import uuid
from concurrent.futures import ThreadPoolExecutor
from unittest.mock import patch as override

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Userland"))
import linuxarm64
from linuxarm64 import LinuxProcess, APPLE_TOOL_FRAME


def main(service, desktop=None, fonts=None, *, pipeline_only=False):
    with tempfile.TemporaryDirectory() as folder:
        profile = Path(folder)
        root = profile / "root"
        for name in ("tmp", "proc", "root", "var/lib/agenticos", "opt/agenticos/apps"):
            (root / name).mkdir(parents=True)
        shutil.copy2(service, root / "opt/agenticos/agenticos")
        probe = root / "desktop"
        if desktop:
            shutil.copy2(desktop, probe)
            shutil.copytree(fonts, root / "fonts")
            (root / "etc").mkdir()
            (root / "dev").mkdir()
            (root / "etc/passwd").write_text("agenticos:x:1000:1000:AgenticOS:/tmp:/bin/sh\n")
        else:
            subprocess.run(["zig","cc","-target","aarch64-linux-musl","-static","-O2","-x","c","-","-o",probe],
                           input=b"#include <unistd.h>\nint main(void){sleep(45);return 1;}\n",check=True)
        control, guest = socket.socketpair()
        host, output = socket.socketpair()
        host.settimeout(15)
        process = LinuxProcess(root, profile, width=64, height=64, control=guest.fileno(), wire=output.fileno())
        def check():
            def receive(n):
                data = b""
                while len(data) < n:
                    block = host.recv(n-len(data))
                    assert block
                    data += block
                return data

            def submit(payload):
                tag = str(uuid.uuid4())
                message = ["app-library", APPLE_TOOL_FRAME, tag+"\t"+payload, ""]
                control.sendall((json.dumps(message)+"\n").encode())
                return tag

            def response():
                magic, kind, size = struct.unpack("<2sBH", receive(5))
                assert size <= 16384, size
                text = receive(size).decode()
                assert magic == b"\xa5\x5a" and kind == APPLE_TOOL_FRAME, (kind, text[:80])
                received, data = text.split("\t",1)
                return received, json.loads(data)

            def call(payload):
                tag = submit(payload)
                received, result = response()
                assert received == tag
                return result

            try:
                start = time.monotonic()
                if desktop:
                    page = call("workspace\tlist")
                    assert [t["name"] for t in page["tools"]] == ["desktop_workspaces","desktop_open_background"], page
                    page = call("workspace\tlist-v2")
                    assert [t["name"] for t in page["tools"]] == ["desktop_workspaces","desktop_open_background","desktop_open_group"], page
                    for invalid in ['desktop_open_background\t{"id":"calculator","target":"new"}',
                                    'workspace\tdesktop_switch_workspace\t{"target":"1"}',
                                    'workspace\tdesktop_open_background\t{"id":"installer","target":"new"}']:
                        assert "error" in call(invalid)
                    for _ in range(400):
                        if (root / "tmp/desktops-ready").exists():
                            break
                        time.sleep(.05)
                    assert (root / "tmp/desktops-ready").exists()
                    read = "workspace\tdesktop_workspaces\t{}"
                    before = call(read)
                    assert before.get("current") == 1 and len(before["desktops"]) == 1, before
                    result = call('workspace\tdesktop_open_background\t{"id":"calculator","target":"new"}')
                    assert result.get("current") == 1 and len(result["desktops"]) == 2, result
                    assert result["desktops"][1]["windows"] == [{"id":"calculator","minimized":False}], result
                    assert call(read) == result
                    group = call('workspace\tdesktop_open_group\t{"ids":"calculator,clock","target":"2"}')
                    assert group["current"] == 1 and group["desktops"][0] == before["desktops"][0]
                    assert {w["id"] for w in group["desktops"][1]["windows"]} == {"calculator","clock"}
                    assert call(read) == group
                    print("Apple 客體工具權限、背景群組啟動與桌面回讀通過。", flush=True)
                    return
                tools = []
                page = call("list")
                while True:
                    assert page["tools"]
                    tools.extend(page["tools"])
                    print("工具清單累計",len(tools),"項",flush=True)
                    if "next_offset" not in page:
                        break
                    assert page["next_offset"] == len(tools) < 128
                    page = call("list\t" + str(len(tools)))
                assert len(tools) == len({t["name"] for t in tools})
                print("取得工具清單", len(tools), "耗時", round(time.monotonic()-start,3), flush=True)
                names = {t["name"] for t in tools}
                pipeline = dict(text='{"rows":[{"id":"001","n":3},{"id":"002","n":12},{"id":"003","n":2}]}',
                                steps=json.dumps([
                                    {"op":"select","pointer":"/rows"},
                                    {"op":"filter","pointer":"/n","test":"gt","value":"2"},
                                    {"op":"rank","pointer":"/n","limit":2},
                                    {"op":"table","from":"records","to":"csv","action":"convert"}
                                ]))
                expected = "id,n\n002,12\n001,3"
                def verify_pipeline(result):
                    assert result == dict(text=expected, bytes=len(expected.encode()), steps=4), result
                if pipeline_only:
                    schema = next(t for t in tools if t["name"] == "data_pipeline")
                    assert schema["strict"] and set(schema["parameters"]["required"]) == pipeline.keys()
                    verify_pipeline(call("data_pipeline\t" + json.dumps(pipeline)))
                    failed = dict(pipeline, steps='[{"op":"select","pointer":"/missing"}]')
                    assert "error" in call("data_pipeline\t" + json.dumps(failed))
                    print("Apple 客體多步資料轉換與失敗回覆通過", flush=True)
                    return
                patch = "--- a/text\n+++ b/text\n@@ -1 +1 @@\n-舊\n+新\n"
                cases = {
                    "data_pipeline": pipeline,
                    "convert_all_units": {"value":"1","from":"GiB"},
                    "find_meeting_time": dict(at="2026-12-16T00:00:00Z",minutes="30",cities="Asia/Taipei,Asia/Tokyo"),
                    "json_pointer_page": dict(text='{"a":42}', pointer="/a", page="1"),
                    "json_rank": {"text":"[2,3,1]","from":"array","rows_pointer":"","pointer":"","order":"asc","limit":"2"},
                    "json_set": dict(text="[1,2]",right="[2,3]",mode="intersection"),
                    "json_concat": dict(text="[1]",right="[2]"),
                    "json_zip": dict(text="[1]",right="[2]"),
                    "text_lines": dict(text="a\na\nb",mode="unique"),
                    "board_replay": dict(record="go 9 B9 A9 A8 pass pass"),
                    "board_variation": dict(record="gomoku 15 H8 I8", step="1", moves="J8"),
                    "mines_hint": dict(board="11#/###"),
                    "tide_hint": dict(board="/".join(["000000000"] * 14 + ["111111000"]), placement="1 0 4 2"),
                    "tide_drop": dict(board="/".join(["000000000"] * 14 + ["111111000"]), placement="1 0 7"),
                    "starlight_hint": dict(board="0011/0111/1111/1111"),
                    "starlight_play": dict(board="0011/0111/1111/1111", moves="A1"),
                    "timesheet_total": dict(request="2026-12-15\t09:00\t17:00\t30"),
                    "image_size_calc": dict(source="4032x3024", target="1920x1080", anchor="center"),
                    "subnet_calc": dict(query="192.168.1.10/24 192.168.1.20"),
                    "workday_calc": dict(request='{"start":"2024-02-28","offset":2,"holidays":["2024-02-29"]}'),
                    "json_find_key": dict(text='{"a":42}', key="a"),
                    "text_patch": dict(text="舊\n",patch=patch),
                    "text_patch_reverse": dict(text="新\n",patch=patch),
                    "table_tools": {"text":"a,b\n1,2","from":"csv","to":"tsv","action":"transpose"},
                    "table_join": {"text":"id,n\nA,2","from":"csv","to":"csv","lookup":"id,price\nA,12",
                                   "lookup_format":"csv","join":'{"left":[1],"right":[1],"mode":"inner"}'},
                    "json_keys": dict(text='{"a":42}', pointer=""),
                    "json_merge": dict(text='{"a":1}',patch='{"b":2}'),
                    "json_patch": dict(before='{"a":1}',after='{"a":2}'),
                    "json_apply": dict(text='{"a":1}',patch='[{"op":"replace","path":"/a","value":2}]'),
                    "json_compare_records": dict(before='[{"id":1,"a":1}]',after='[{"id":1,"a":2}]',
                                                 pointer="",key="/id",offset="0"),
                    "system_pressure": {},
                    "memory_status": {},
                    "calculate": dict(expression="6*7"),
                    "calculate_integer": dict(expression="6*7", bits="32", base="10", signed="true"),
                    "split_bill": dict(request=json.dumps(dict(decimals=0,people=[dict(name="A",paid="101"),dict(name="B",paid="0")]))),
                    "permission_mode": dict(mode="0755"),
                    "permission_umask": dict(mask="027"),
                    "color_contrast": dict(foreground="#000", background="#fff"),
                    "text_frequency": dict(text="甲 乙 甲", mode="words"),
                    "text_stats": dict(text="文字🌏"),
                    "text_diff_ranges": dict(left="a\nb\n", right="a\nx\ny\n", context="1"),
                    "text_diff_whitespace": dict(left=" a", right="a", context="0", whitespace="edges"),
                    "text_diff_select": dict(left="a\nb\n", right="x\na\nc\n", context="0", hunks="2"),
                    "text_diff": dict(left="舊", right="新", context="1"),
                    "data_codec": {"text": "ab", "from": "utf8", "to": "hex"},
                    "data_checksums": {"text": "abc", "from": "utf8", "expected": ""},
                    "data_verify_checksum_entry": {"text":"abc","from":"utf8","manifest":"0"*64+"  sample","filename":"sample"},
                    "convert_world_time": {"local":"2026-11-01T01:30", "from":"America/New_York", "to":"台北"},
                    "timestamp_convert": {"text": "0", "from": "s"},
                    "json_pointer": dict(text='{"a":42}', pointer="/a"),
                    "json_tools": dict(text="[1, 2]", mode="compact"),
                    "table_query": {"text": "a,b\n1,2", "from": "csv", "to": "tsv", "query": '{"limit":1}'},
                    "uuid_inspect": dict(text=str(uuid.uuid4())),
                    "regex_test": dict(request='{"pattern":"abc","text":"abc"}'),
                }
                assert names == cases.keys(), (names - cases.keys(), cases.keys() - names)
                results = {}
                for tool in tools:
                    name = tool["name"]
                    assert tool["strict"] and set(tool["parameters"]["required"]) == cases[name].keys()
                    results[name] = call(name + "\t" + json.dumps(cases[name], ensure_ascii=False))
                    assert "error" not in results[name], (name, results[name])
                assert results["workday_calc"]["end"] == "2024-03-04"
                assert results["tide_hint"]["moves"] == ["right","right","right","drop"]
                assert results["tide_drop"]["waves"] == [1]
                assert results["starlight_play"]["solved"]
                assert results["image_size_calc"]["crop_in_source"]["y"] == 378
                assert results["subnet_calc"]["contains"]
                assert json.loads(results["json_set"]["text"]) == [2]
                assert json.loads(results["json_zip"]["text"]) == [[1,2]]
                assert json.loads(results["json_concat"]["text"]) == [1,2]
                assert json.loads(results["text_diff_ranges"]["text"]) == dict(
                    hunk=1, old_start=2, old_count=1, new_start=2, new_count=2)
                verify_pipeline(results["data_pipeline"])
                # 不等第一筆回覆，先將四項不同工作送往同一條客體通道。
                batch = {submit(name + "\t" + json.dumps(cases[name], ensure_ascii=False)): results[name]
                         for name in ("table_join", "json_patch", "text_patch_reverse", "data_codec")}
                assert len(batch) == 4
                while batch:
                    received, result = response()
                    assert batch.pop(received) == result
                print("四筆工具連續送出，識別碼和各自單獨執行的結果相符", flush=True)
                # 同一個客體切換測試讀值，確認壓力變化會改變實際排程。
                for level, workers in [("normal",4), ("critical",1), ("warning",2), ("normal",4)]:
                    memory = ("MemTotal: 8388608 kB\nMemAvailable: 4194304 kB\n"
                              "AgenticOSEstimated: 1 kB\nAgenticOSActiveCPUs: 8\n"
                              f"AgenticOSMemoryPressure: {level}\n").encode()
                    with override.object(linuxarm64, "memory_info", return_value=memory):
                        budget = call("system_pressure\t{}")["agent_dispatch"]
                        assert budget["workers"] == workers, budget
                        print("模擬記憶體壓力",level,"並行上限",workers,flush=True)
                        started = time.monotonic()
                        slow = submit("text_diff\t" + json.dumps(dict(left="a\n"*240, right="b\n"*240, context="0")))
                        quick = submit("text_stats\t" + json.dumps(cases["text_stats"]))
                        replies = {}
                        for _ in range(2):
                            tag, result = response()
                            replies[tag] = result
                            print("文字比對" if tag == slow else "文字統計", round(time.monotonic()-started,3), "秒", flush=True)
                        assert replies[quick] == results["text_stats"]
                        assert replies[slow]["removed"] == replies[slow]["added"] == 240
                        assert next(iter(replies)) == (slow if workers == 1 else quick)
                # 先讓兩筆請求都碰到單槽限制，下一次調度時才解除壓力。
                samples = 0
                def recovering():
                    nonlocal samples
                    samples += 1
                    return memory.replace(b"normal", b"critical") if samples <= 2 else memory

                with override.object(linuxarm64, "memory_info", side_effect=recovering):
                    started = time.monotonic()
                    slow = submit("text_diff\t" + json.dumps(dict(left="a\n"*500, right="b\n"*500, context="0")))
                    quick = submit("text_stats\t" + json.dumps(cases["text_stats"]))
                    first, result = response()
                    assert first == quick and result == results["text_stats"] and samples >= 3
                    print("工作進行中恢復並行，短查詢耗時",round(time.monotonic()-started,3),"秒",flush=True)
                    last, result = response()
                    assert last == slow and result["added"] == result["removed"] == 500
                assert results["text_patch"]["text"] == "新\n"
                assert results["text_patch_reverse"]["text"] == "舊\n"
                assert results["table_tools"]["text"] == "a\t1\nb\t2"
                assert results["table_join"]["text"] == "id,n,price\nA,2,12"
                assert json.loads(results["json_keys"]["text"]) == ["a"]
                assert json.loads(results["json_merge"]["text"]) == {"a":1,"b":2}
                assert json.loads(results["json_apply"]["text"]) == {"a":2}
                assert json.loads(results["json_patch"]["text"])[0]["path"] == "/a"
                assert "/a" in json.dumps(results["json_compare_records"])
                assert "42" in str(results["calculate"])
                assert results["system_pressure"]["agent_dispatch"]["workers"] >= 1
                assert results["data_codec"]["text"] == "6162"
                escaped = call("data_codec\t" + json.dumps({
                    "text":"U+4E2D U+1F9E9", "from":"codepoints", "to":"unicode-escape"
                }))
                assert escaped["text"] == r"\u4E2D\uD83E\uDDE9", escaped
                for name in ("data_codec", "data_checksums"):
                    tool = next(item for item in tools if item["name"] == name)
                    formats = tool["parameters"]["properties"]["from"]["enum"]
                    assert {"base32", "base32hex"} <= set(formats)
                encoded = call('data_codec\t{"text":"abc","from":"utf8","to":"base32hex"}')
                digest = call("data_checksums\t" + json.dumps({
                    "text": encoded["text"], "from": "base32hex", "expected": ""
                }))
                assert digest == results["data_checksums"]
                customers = call("table_query\t" + json.dumps({
                    "text": "店,顧客\n北,01\n北,1\n北,01\n北, ", "from":"csv", "to":"csv",
                    "query": '{"header":true,"group_by":[1],"nonblank":[2],"distinct":[2]}'
                }))
                assert customers["text"] == "店,count,nonblank_2,distinct_2\n北,4,3,2", customers
                duplicates = call("json_tools\t" + json.dumps({"text": '{"a":1,"a":2}', "mode":"duplicates"}))
                assert json.loads(duplicates["text"])[0]["pointer"] == "/a"
                assert results["json_tools"]["text"] == "[1,2]"
                summary = call("json_tools\t" + json.dumps(dict(mode="summary", text='{"x":[],"x":false}')))
                assert json.loads(summary["text"]) == dict(arrays=1, booleans=1, keys=2, max_depth=2,
                    nulls=0, numbers=0, objects=1, strings=0, values=3)
                matches = results["convert_world_time"]["matches"]
                assert [m["destinations"][0]["time"] for m in matches] == ["13:30", "14:30"]
                assert results["split_bill"]["transfers"][0]["amount"] == "50"
                assert results["permission_mode"]["symbolic"] == "rwxr-xr-x"
                assert results["permission_umask"]["directory"]["octal"] == "0750"
                assert results["color_contrast"]["ratio"] == 21
                assert results["text_frequency"]["items"][0] == dict(text="甲",count=2,truncated=False)
                assert results["timestamp_convert"]["iso_week"] == "1970-W01-4"
                week = call('timestamp_convert\t{"from":"iso_week","text":"2020-W53-5"}')
                assert week["ordinal"] == "2021-001" and week["utc"] == "2021-01-01T00:00:00.000Z"
                assert "error" in call('desktop.open_app\t{}')
                assert "error" in call('calculate\t{}')
                large = dict(text="x" * 9000, **{"from": "utf8", "to": "hex"})
                assert "16 KiB" in call("data_codec\t" + json.dumps(large))["error"]
                assert "42" in str(call('calculate\t{"expression":"6*7"}'))
                print("工具查詢、計算、主機壓力、中文與錯誤隔離通過", flush=True)
            finally:
                control.sendall(b'["exit"]\n')
        try:
            args, env = ["/desktop"], ["LANG=C","HOME=/tmp"]
            if desktop:
                args.append("/fonts")
                env.append("AOS_VIRTUAL_DESKTOP_IPC=1")
            process.load(probe, args, env, "/desktop")
            with ThreadPoolExecutor(max_workers=1) as pool:
                test = pool.submit(check)
                process.run()
                test.result()
        finally:
            process.shutdown()
            guest.close()
            host.close()
            control.close()
            output.close()


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[2] == "--pipeline":
        main(Path(sys.argv[1]).resolve(strict=True), pipeline_only=True)
        raise SystemExit(0)
    if len(sys.argv) not in (2,4):
        raise SystemExit("請指定 ARM64 服務程式，可另附 window_switcher_smoke 執行檔與字型目錄")
    main(*(Path(arg).resolve(strict=True) for arg in sys.argv[1:]))
