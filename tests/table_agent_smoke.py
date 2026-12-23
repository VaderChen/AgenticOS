"""檢查桌面 Agent 與按需 MCP 取得相同的表格轉換、樞紐和跨表查找結果。"""
import csv
import io
import json
import random
import subprocess
import sys

binary = sys.argv[1]
source = "店,月,額\n北,02,1\n南,01,0\n北,02,2"
cases = [
    ("table_tools", dict(action="transpose"), "店,北,南,北\n月,02,01,02\n額,1,0,2"),
    ("table_query", dict(query=json.dumps(dict(header=True, group_by=[1], pivot=[2], sum=[3], avg=[3]))),
     "店,02_sum_3,02_avg_3,01_sum_3,01_avg_3\n北,3,1.5,,\n南,,,0,0"),
    ("table_query", dict(query=json.dumps(dict(header=True, partition_by=[1], window=2,
                                              moving_distinct=[2], moving_duplicates=[2]))),
     "店,月,額,moving_distinct_2,moving_duplicates_2\n北,02,1,1,0\n南,01,0,1,0\n北,02,2,1,1"),
    ("table_query", dict(query=json.dumps(dict(header=True, partition_by=[1], partition_median=[3],
                                              partition_iqr=[3], partition_mode=[2], partition_duplicates=[2]))),
     "店,月,額,partition_median_3,partition_iqr_3,partition_duplicates_2,partition_mode_2\n北,02,1,1.5,0.5,1,02\n南,01,0,0,0,0,01\n北,02,2,1.5,0.5,1,02"),
    ("table_query", dict(query=json.dumps(dict(header=True, group_by=[1], pivot=[2], pivot_totals=True,
                                              sum=[3], avg=[3], columns=[1,6,7]))),
     "店,total_sum_3,total_avg_3\n北,3,1.5\n南,0,0"),
    ("table_query", dict(query=json.dumps(dict(header=True, group_by=[1], pivot=[2], pivot_totals=True,
                                              pivot_column_totals=True, avg=[3]))),
     "店,02,01,total_avg_3\n北,1.5,,1.5\n南,,0,0\ntotal,1.5,0,1"),
    ("table_join", dict(lookup="店,代碼\n北,001\n南,002", lookup_format="csv",
                        join=json.dumps(dict(mode="left", left=[1], right=[1]))),
     "店,月,額,代碼\n北,02,1,001\n南,01,0,002\n北,02,2,001"),
]
for flags in [["--desktop-agent"], ["--allow", "table_tools,table_query,table_join", "--defer-tools"]]:
    requests = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized")]
    for i, (name, options, _) in enumerate(cases, 2):
        params = dict(name=name, arguments={"from": "csv", "to": "csv", "text": source, **options})
        if "--defer-tools" in flags:
            params = dict(name="agenticos.call", arguments=params)
        requests.append(dict(id=i, method="tools/call", params=params))
    wire = "".join(json.dumps(dict(jsonrpc="2.0", **r)) + "\n" for r in requests)
    out = subprocess.check_output([binary, "--mcp", *flags], input=wire, text=True, timeout=15)
    replies = {r["id"]: r for r in map(json.loads, out.splitlines()) if "id" in r}
    for i, (name, _, expected) in enumerate(cases, 2):
        result = replies[i]["result"]
        assert result.get("structuredContent", {}).get("text") == expected, (name, result)
    print(flags[-1], "轉換、樞紐、移動相異與重複計數、分區中位數與眾數、跨表查找通過")

# 同一來源欄混用數值及文字統計，逐列核對分組版，包含空白、負數及大額小數。
def run(data,q):
    p=subprocess.run([binary,"--table","csv","csv","--query",json.dumps(q)],input=data,text=True,check=True,capture_output=True)
    return list(csv.reader(io.StringIO(p.stdout)))
rng=random.Random(764)
ops="sum avg min max median q1 q3 iqr range nonblank distinct blank duplicates mode first_nonblank last_nonblank".split()
detail="sum avg min max range median q1 q3 iqr nonblank distinct blank duplicates mode first_nonblank last_nonblank".split()
for n in [1,5,39,200,800]:
    rows=[(str(rng.randrange(17)),rng.choice([".01","-.9","2.001","-1234.00003","0","000","02","3.5",""," ","9007199254740993.001"])) for _ in range(n)]
    data='\n'.join(','.join(r) for r in rows)
    totals=run(data,dict(group_by=[1],**{op:[2] for op in ops}))
    expected={k:dict(zip(ops,values)) for k,count,*values in totals}
    # 交錯插入三種類別，跨類別的總計應與直接從明細分組的結果一致。
    source_rows = "組,值,類別\n" + "\n".join(f"{k},{x},{i%3}" for i,(k,x) in enumerate(rows))
    matrix = run(source_rows, dict(header=True, group_by=[1], pivot=[3], pivot_totals=True,
                                   **{op:[2] for op in ops}))
    assert matrix[0][-len(ops):] == [f"total_{op}_2" for op in ops]
    assert [row[0] for row in matrix[1:]] == list(expected)
    for row in matrix[1:]:
        assert row[-len(ops):] == [expected[row[0]][op] for op in ops]
    stats = {op: [2] for op in ops}
    full = run(source_rows, dict(header=True, group_by=[1], pivot=[3], pivot_totals=True,
                                 pivot_column_totals=True, **stats))
    by_category = run(source_rows, dict(header=True, group_by=[3], **stats))
    all_data = run(source_rows, dict(header=True, **stats))
    assert full[:-1] == matrix
    assert full[-1] == ["total"] + [v for row in by_category[1:] for v in row[2:]] + all_data[1][1:]
    expanded=run(data,dict(partition_by=[1],**{"partition_"+op:[2] for op in ops}))
    assert len(expanded)==n
    for (key,x),out in zip(rows,expanded):
        assert out==[key,x]+[expected[key][op] for op in detail],(key,x,out,expected[key])
print("交錯分區、樞紐列、欄和全表總計與 16 項統計共用欄位，1045 列與分組報表一致")
