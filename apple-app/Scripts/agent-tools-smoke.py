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
                    # 只有背景啟動權限的對話，即使擁有正確版本也不可改名。
                    args = json.dumps(dict(target="1", name="測試", revision=before["revision"]))
                    assert "error" in call("workspace\tdesktop_rename_workspace\t" + args)
                    assert "error" in call("desktop_rename_workspace\t" + args)
                    assert call(read) == before
                    result = call('workspace\tdesktop_open_background\t{"id":"calculator","target":"new"}')
                    assert result.get("current") == 1 and len(result["desktops"]) == 2, result
                    assert result["desktops"][1]["windows"] == [{"id":"calculator","minimized":False}], result
                    assert call(read) == result
                    group = call('workspace\tdesktop_open_group\t{"ids":"calculator,clock","target":"2"}')
                    assert group["current"] == 1 and group["desktops"][0] == before["desktops"][0]
                    assert {w["id"] for w in group["desktops"][1]["windows"]} == {"calculator","clock"}
                    assert call(read) == group
                    print("Apple 客體工具權限、未授權改名拒絕、背景群組啟動與桌面回讀通過。", flush=True)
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
                sample_id = "3de9c9a3-7f2d-4d84-87f0-545a9b96378b"
                cases = {
                    "estimate_transfer": dict(a="1", unit_a="GB", b="100", unit_b="Mbps", percent="100"),
                    "team_plan": dict(request=r'{"limit":20,"mode":"teams","offset":0,"rows":"小林\t設計\tin\n小安\t設計\tin\n阿杰\t研發\tin\n小雨\t研發\tin\n小明\t行銷\tin\n阿文\t行銷\tout","seed":0,"size":2,"spread":true}'),
                    "frame_memory": dict(size="1920x1080", format="rgba8", alignment="256", buffers="3", fps="60"),
                    "permission_compare": dict(before="0644", after="0600"),
                    "permission_apply_umask": dict(mask="027", mode="0666"),
                    "cron_preview": dict(expression="0 9 * * MON-FRI", after="2026-12-18T09:00", count="2"),
                    "uuid_convert": dict(text=sample_id, format="compact"),
                    "uuid_filter": dict(text=sample_id+"\n"+sample_id, format="standard", mode="unique"),
                    "timestamp_zoned": {"text":"0", "from":"s", "zone":"Asia/Taipei"},
                    "json_rank_grouped": {"from":"array", "text":'[{"id":"a","n":2},{"id":"a","n":1}]',
                                          "group_pointer":"/id", "rows_pointer":"", "pointer":"/n",
                                          "order":"desc", "limit":"1"},
                    "image_print_size": dict(source="3600x2400", paper="300x200", ppi="300"),
                    "break_even": dict(fixed="120", price="10", variable="4", target="30", units="20"),
                    "weighted_average": dict(request='{"items":[{"name":"作業","weight":"3","score":"80"},'
                                                     '{"name":"期末","weight":"2"}],"target":"85"}'),
                    "compare_unit_prices": dict(request='{"items":[{"name":"A","price":"10","quantity":"250","unit":"g"},'
                                                        '{"name":"B","price":"32","quantity":"1","unit":"kg"}]}'),
                    "compare_lists": dict(request=json.dumps(dict(left="A\nB", right="A\nC", filter="different"))),
                    "meal_plan": dict(request='{"items":[{"meal":"午餐","from":2,"to":3,"name":"白米","amount":"200","unit":"g","stock":"100","pack_size":"500","pack_price":"48"},{"meal":"午餐","from":2,"to":3,"name":"雞蛋","amount":"2","unit":"顆","stock":"1","pack_size":"6","pack_price":"60"},{"meal":"晚餐","from":1,"to":1,"name":"白米","amount":"1/4","unit":"kg"},{"meal":"晚餐","from":1,"to":1,"name":"蔥"}]}'),
                    "recipe_scale": dict(request='{"from":2,"to":3,"items":[{"name":"米","amount":"2","unit":"杯"}]}'),
                    "trip_cost": dict(request='{"km":"120","people":2,"vehicle":{"unit":"km_per_l","rate":"12","price":"30"}}'),
                    "raid_capacity": dict(request='{"size":"4","unit":"TB","drives":5,"spares":1}'),
                    "expense_claim": dict(request=json.dumps(dict(rows="2028-02-29\t車票\t650\tpersonal\tA\n2028-03-01\t住宿\t1800\tcompany",advance="500"))),
                    "sales_quote": dict(request=json.dumps(dict(rows="設計\t2.5\t800\t10\n印刷\t100\t3", tax_rate="5", inclusive=True))),
                    "decision_matrix": dict(request=r'{"criteria":"含稅價\t45\t90000\t50000\t80000\n交期（天）\t25\t30\t5\t21\n保固（月）\t30\t6\t36\t12","eligible_only":false,"limit":20,"offset":0,"rows":"松林\t62000\t12\t24\n海灣\t72000\t8\t36\n晴川\t52000\t22\t36"}'),
                    "shift_plan": dict(request=r'{"end":"2028-03-01T06:00","issues_only":false,"limit":20,"minimum":2,"offset":0,"rows":"阿辰\t2028-02-29T22:00\t2028-03-01T02:00\n小林\t2028-02-29T22:00\t2028-03-01T00:00\n阿辰\t2028-03-01T01:00\t2028-03-01T03:00\n美玲\t2028-03-01T02:00\t2028-03-01T06:00\n文杰\t2028-03-01T03:00\t2028-03-01T06:00","start":"2028-02-29T22:00"}'),
                    "purchase_plan": dict(request=json.dumps(dict(rows="文具行\tA4\t5\t2\t3\t20\t6\t4\t1.25"))),
                    "subscription_calendar": dict(request='{"year":2028,"month":2,"items":[{"name":"甲","amount":"1.20","cycle":"monthly","start":"2028-01-31"}]}'),
                    "energy_cost": dict(request='{"days":30,"rate":"3","items":[{"name":"螢幕","watts":"40","hours":"8"}]}'),
                    "url_inspect": dict(request='{"url":"https://example.org/?a=1&utm_source=test","remove_tracking":true}'),
                    "percentage_calc": dict(request='{"mode":"change","a":"80","b":"100","digits":2}'),
                    "table_compare": dict(request=json.dumps(dict(before="ID,n\n01,2", after="n,ID\n3,01", keys=["ID"]))),
                    "mail_merge": dict(request=json.dumps(dict(template="{{姓名}}好", data="姓名\n小美"))),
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
                cases["cron_overlap"] = dict(cases["cron_preview"], other="0 9 * * MON")
                cases["cron_windows"] = dict(cases["cron_overlap"], minutes="15", other_minutes="20")
                reports = {
                    "table_stack": dict(tables=[dict(name=s,format="csv",text="數量\n"+n)
                                                  for s,n in [("甲","1"),("乙","2")]]),
                    "context_preview": dict(messages=[dict(role="user",content="測試")]),
                    "trace_report": dict(current=json.dumps([dict(ph="X",ts=0,dur=5000,pid=1,tid=1,name="Frame")])),
                    "har_report": dict(current=json.dumps(dict(log=dict(entries=[
                        dict(startedDateTime="2026-01-01T00:00:00.000Z",time=120,
                             request=dict(method="GET",url="https://demo.test/"),response=dict(status=200,bodySize=512))
                    ])))),
                    "cashflow_report": dict(data="2028-01-01,甲,-20"),
                    "budget_report": dict(data="甲,60,20"),
                    "storage_report": dict(data="12,a.log"),
                    "aging_report": dict(data="甲,A,2028-01-01,20", as_of="2028-01-31"),
                    "reconcile_report": dict(ledger="A,20", statement="A,20"),
                    "table_profile": dict(data="甲,乙\n1,2"),
                    "table_mask": dict(format="csv",data="甲,乙\n1,2", columns=[dict(name="甲",action="keep")]),
                    "usage_report": dict(records=[dict(model="A",input_tokens=7,output_tokens=4)]),
                    "meeting_poll": dict(slots=["10:00"],people=[dict(name="甲",votes="Y")]),
                    "meeting_windows": dict(at="2026-03-09T00:00:00Z",days=1,minutes=30,
                                            people=[dict(name=name,zone=city,weekdays="12345",hours="09:00-17:00")
                                                    for name,city in [("甲","台北"),("乙","東京")]]),
                    "batch_plan": dict(capacity=10,items=[dict(name="甲",size=5)]),
                    "env_compare": dict(base="REGION=west\nMODE=dev", target="MODE=prod"),
                    "coverage_report": dict(current="SF:cart.ts\nDA:8,0\nend_of_record",baseline="SF:cart.ts\nDA:8,2\nend_of_record"),
                    "test_stability": dict(runs=[f"<testsuite><testcase name='cart'>{status}</testcase></testsuite>"
                                                 for status in ("","<failure/>","")]),
                    "junit_report": dict(current='<testsuite name="Store"><testcase name="checkout" time="0.21"><failure message="Expected 201"/></testcase><testcase name="search" time="0.28"/></testsuite>', baseline='<testsuite name="Store"><testcase name="checkout" time="0.15"/><testcase name="search" time="0.04"/></testsuite>'),
                    "schema_migration": dict(before=True, after=dict(type="integer"), samples_jsonl='1\n"2"'),
                    "output_check": dict(schema=dict(type="integer"),value=3),
                    "output_eval": dict(suite=dict(cases=[dict(id="A")],expect=[dict(pointer="/n",gte=1)]),
                                        outputs=dict(A=dict(n=2))),
                    "xml_inspect": dict(xml="<r><a/></r>",format="list",query="a"),
                }
                cases.update({name:dict(request=json.dumps(value,ensure_ascii=False)) for name,value in reports.items()})
                assert names == cases.keys(), (names - cases.keys(), cases.keys() - names)
                results = {}
                for tool in tools:
                    name = tool["name"]
                    assert tool["strict"] and set(tool["parameters"]["required"]) == cases[name].keys()
                    results[name] = call(name + "\t" + json.dumps(cases[name], ensure_ascii=False))
                    assert "error" not in results[name], (name, results[name])
                assert results["estimate_transfer"]["seconds"] == 80
                assert results["frame_memory"]["frame_bytes"] == 1920 * 1080 * 4
                assert results["permission_compare"]["removed"]["octal"] == "0044"
                assert results["permission_apply_umask"]["result"]["octal"] == "0640"
                assert results["cron_preview"]["runs"] == ["2026-12-21T09:00", "2026-12-22T09:00"]
                assert results["uuid_convert"]["values"] == [sample_id.replace("-", "")]
                assert results["uuid_filter"]["values"] == [sample_id]
                assert results["timestamp_zoned"]["local"] == "1970-01-01T08:00:00.000+08:00"
                assert json.loads(results["json_rank_grouped"]["text"]) == [dict(id="a", n=2)]
                assert results["image_print_size"]["fit"]["ppi"] == 304
                assert results["break_even"]["break_even_units"] == 20
                assert results["weighted_average"]["required_average"] == "92.50"
                assert results["compare_unit_prices"]["items"][0]["name"] == "B"
                assert results["compare_lists"]["different"] == 2
                assert results["meal_plan"]["total"] == "108.00"
                assert results["recipe_scale"]["items"][0]["scaled"] == "3"
                assert results["trip_cost"]["vehicle"]["energy_cost"] == "300.00"
                raid = {row["level"]: row["usable"] for row in results["raid_capacity"]["levels"]}
                assert raid[5] == "12.000" and raid[6] == "8.000"
                assert results["subscription_calendar"]["items"][0]["date"] == "2028-02-29"
                assert results["env_compare"]["summary"]["missing"] == 1
                assert results["env_compare"]["summary"]["changed"] == 1
                assert results["coverage_report"]["summary"]["regressed"] == 1
                assert results["coverage_report"]["summary"]["below"] is True
                assert results["test_stability"]["summary"]["unstable"] == 1
                assert results["junit_report"]["summary"]["regressed"] == results["junit_report"]["summary"]["slower"] == 1
                assert results["schema_migration"]["summary"]["regressed"] == 1
                assert results["schema_migration"]["items"][1]["after"] == dict(pointer="",keyword="type")
                assert results["expense_claim"]["due"] == "150.00" and results["expense_claim"]["total"] == "2450.00"
                assert results["sales_quote"]["net"] == "2000.00" and results["sales_quote"]["tax"] == "100.00"
                assert results["sales_quote"]["total"] == "2100.00"
                # 用長品名跨越通道的單頁上限，核對續頁不漏列也不重複。
                lines = ("林" * 64 + "\t3\t5\t10\n") * 50
                offset = 0
                while offset < 50:
                    query = dict(rows=lines, limit=50, offset=offset)
                    args = dict(request=json.dumps(query, ensure_ascii=False))
                    page = call("sales_quote\t" + json.dumps(args, ensure_ascii=False))
                    assert page["total"] == "675.00" and 0 < page["page_size"] < 50
                    assert page["items"][0]["row"] == offset + 1
                    offset += len(page["items"])
                    assert page["next_offset"] == (None if offset == 50 else offset)
                print("長品名報價跨頁與 Apple 16 KiB 通道通過")
                assert results["team_plan"]["included"] == 5 and results["team_plan"]["excluded"] == 1
                assert [p["row"] for p in results["team_plan"]["items"]] == [1, 3, 5, 2, 4, 6]
                assert results["decision_matrix"]["winner"] == "海灣"
                assert results["decision_matrix"]["items"][2]["blocked"] == ["交期（天）"]
                assert results["table_stack"]["items"] == [["1"], ["2"]]
                assert results["context_preview"]["compaction_plan"]["status"] == "fits"
                assert results["trace_report"]["items"][0]["self_us"] == 5000
                assert results["har_report"]["items"][0]["ms"] == 120
                assert results["shift_plan"]["items"][2]["conflicts"] == [1, 3]
                assert results["shift_plan"]["missing_person_minutes"] == 120
                assert results["shift_plan"]["staffed_person_minutes"] == 840
                assert results["purchase_plan"]["subtotal"] == "30.00"
                assert results["subscription_calendar"]["annual_total"] == "14.40"
                assert results["energy_cost"]["items"][0]["cost"] == "28.80"
                assert results["url_inspect"]["output"] == "https://example.org/?a=1"
                assert results["percentage_calc"]["value"] == "25.00"
                assert results["table_compare"]["changes"][0]["after"] == ["01","3"]
                assert results["mail_merge"]["items"][0]["text"] == "小美好"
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

                # 比對工作有時比 250 ms 的壓力重查週期還快。只延後第一條客體工作執行緒
                # 的起跑時間，讓客體自己重查額度，兩項工作仍完整執行並核對結果。
                new_thread = linuxarm64.Thread
                def delayed_worker(*args, **kwargs):
                    thread = new_thread(*args, **kwargs)
                    if samples == 1:
                        thread.runnable_at = time.monotonic() + 0.5
                    return thread

                with override.object(linuxarm64, "memory_info", side_effect=recovering), \
                     override.object(linuxarm64, "Thread", delayed_worker):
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
