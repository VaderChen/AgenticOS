"""用原始行號驗證每類和全體的分配、容量限制、續頁與工具授權。"""
import json
import subprocess
import sys

binary = sys.argv[1]
mac = "--mac" in sys.argv
tool = "team_plan"


def encode(value):
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def run(*args, data="", fail=False):
    p = subprocess.run([binary, *args], input=data, encoding="utf-8", capture_output=True, timeout=30)
    assert bool(p.returncode) == fail, (args, p.stderr[:150])
    if fail:
        assert not p.stdout and "私人測試資料" not in p.stderr
    return p.stdout


def check(request):
    members = {}
    for i, line in enumerate(request["rows"].splitlines(), 1):
        if line.strip():
            name, tag, state = (line.split("\t") + ["", ""])[:3]
            members[i] = name.strip(), tag.strip(), state.strip() != "out"
    active = sum(m[2] for m in members.values())
    size = request["size"]
    groups = size if request.get("mode", "teams") == "teams" else (active + size - 1) // size
    all_rows = []
    while True:
        data = run("--team-plan", "-", data=encode(dict(request, offset=len(all_rows))))
        assert len(data.encode()) + 48 <= 16384
        result = json.loads(data)
        assert result["offset"] == len(all_rows) and result["groups"] == len(members)
        assert result["teams"] == groups and result["included"] == active
        assert result["excluded"] == len(members) - active
        assert result["seed"] == request.get("seed", 0)
        assert result["smallest"] == active // groups
        assert result["largest"] == (active + groups - 1) // groups
        assert 0 < len(result["items"]) <= result["page_size"] <= request.get("limit", 20)
        all_rows.extend(result["items"])
        if result["next_offset"] is None:
            break
        assert result["next_offset"] == len(all_rows)
    assert sorted(p["row"] for p in all_rows) == list(members)
    assert all_rows == sorted(all_rows, key=lambda p: (p["team"] or groups + 1, p["row"]))
    counts = {None: [0] * groups}
    for item in all_rows:
        name, tag, present = members[item["row"]]
        assert (name, tag) == (item["name"], item["tag"])
        team = item["team"]
        if not present:
            assert team is None
            continue
        assert 1 <= team <= groups
        counts[None][team - 1] += 1
        if request.get("spread", True):
            counts.setdefault(tag, [0] * groups)[team - 1] += 1
    for c in counts.values():
        assert max(c) - min(c) <= 1, c
    return all_rows


sample = dict(size=2, rows="小林\t研發\n小安\t設計\n\n小林\t研發\n小美\t設計\n小陳\t\tout")
assert [p["row"] for p in check(sample)] == [1, 2, 4, 5, 6]
assert [p["row"] for p in check(dict(sample, spread=False))] == [1, 4, 2, 5, 6]
expected = json.loads(run("--team-plan", encode(sample)))
assert json.loads(run("--team-plan", data=encode(dict(sample, offset=5))))["items"] == []
assert "活動分組" in run("--team-plan", "--help")
assert check(dict(rows=" 單人 ", size=256, mode="capacity"))[0]["team"] == 1
dense = "\r\n".join(f"成員{i%15}\t類別{i*i%11}\t" + ("out" if i % 9 == 0 else "in")
                    for i in range(256))
req = dict(rows=dense, size=13, mode="capacity", seed=4294967295, limit=50)
assigned = check(req)
assert assigned == check(dict(req, limit=27))
assert assigned != check(dict(req, seed=19))
check(dict(req, size=1))
check(dict(req, size=37, mode="teams"))
check(dict(rows="\n".join(["🚀"*64+"\t"+"文"*64] * 64), size=3, limit=50))
for invalid in [dict(size=0),dict(size=257),dict(size=5),dict(size=1.5),dict(mode="invalid"),
                dict(seed=-1),dict(seed=4294967296),dict(seed=1.5),dict(offset=6),dict(limit=0),
                dict(limit=51),dict(spread="false"),dict(rows="\t私人測試資料"),dict(rows="甲\t\tout"),
                dict(rows="私人測試資料\t部門\t遲到"),dict(rows="甲\t乙\tin\t多欄"),
                dict(rows="甲"*65),dict(rows="甲\t"+"乙"*65),dict(rows="甲\u2028乙"),
                dict(rows=dense+"\n人"),dict(rows=" " * 65536),dict(私人測試資料=True)]:
    run("--team-plan", "-", data=encode(dict(sample, **invalid)), fail=True)
print("原行號、同名、出席、組數與容量、類別平衡、256 人、洗牌重現、長列分頁和無效輸入通過")

args = dict(request=encode(sample))
call = dict(name=tool, arguments=args)
assert json.loads(run("--local-tool", tool, data=encode(args))) == expected
modes = [["--allow", tool], ["--allow", tool, "--defer-tools"]]
if not mac:
    for query in ("活動分組", "Team Builder", "グループ分け", "팀 나누기", "app:office.team-plan"):
        matches = json.loads(run("--find-tools", query, "--json", "--limit", "1"))["matches"]
        assert matches[0]["tool"]["name"] == tool, query
    msg = dict(jsonrpc="2.0", id=3, method="tools/call", params=call)
    for flag in ("--allow", "--deny"):
        content = json.loads(run("--local-tool", "--analysis-request", flag, tool, data=encode(msg)))["result"]
        if flag == "--allow":
            assert content["structuredContent"] == expected
        else:
            assert content["isError"] and "structuredContent" not in content
    modes.append(["--desktop-agent"])
    print("四語名稱、套件探索與桌面授權通過")
for options in modes:
    params = dict(name="agenticos.call", arguments=call) if "--defer-tools" in options else call
    requests = [dict(method="initialize",id=1,params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized"),dict(method="tools/list",id=2),
                dict(method="tools/call",id=3,params=params)]
    wire = "".join(encode(dict(jsonrpc="2.0",**m))+"\n" for m in requests)
    replies = [json.loads(s)["result"] for s in run("--mcp", *options, data=wire).splitlines()]
    if options == ["--allow", tool]:
        assert [t["name"] for t in replies[1]["tools"]] == [tool]
    assert replies[-1]["structuredContent"] == expected
flow = dict(calls=[call], outputs={"組數":{"from":0,"pointer":"/teams"}})
assert json.loads(run("--local-tool","--calculate-flow",data=encode(flow)))["result"] == {"組數":2}
print("CLI、本機工具、一般和按需 MCP、純計算工作流程通過")
