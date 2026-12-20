"""以隔離家目錄核對通訊錄的 CLI、工具預檢、MCP、資料一致性及存取範圍。"""
from pathlib import Path
import json
import os
import subprocess
import sys
import tempfile

binary = sys.argv[1]


def raw(*args, text="", fail=False):
    result = subprocess.run([binary, *args], env=env, input=text, capture_output=True, text=True, timeout=20)
    assert bool(result.returncode) == fail, (args, result.stderr, result.stdout)
    return result.stdout


def call(op="contacts_query", *, cli="--contacts", fail=False, **fields):
    output = raw(cli, text=json.dumps(dict(op=op, **fields), ensure_ascii=False), fail=fail)
    return None if fail else json.loads(output)


def mcp(tool, args, *, allow=None, fail=False):
    messages = [
        dict(id=1, method="initialize", params={"protocolVersion": "2025-11-25"}),
        dict(method="notifications/initialized"),
        dict(id=2, method="tools/call", params=dict(name=tool, arguments={"request": json.dumps(args, ensure_ascii=False)})),
    ]
    text = "".join(json.dumps(dict(jsonrpc="2.0", **item))+"\n" for item in messages)
    reply = json.loads(raw("--mcp", "--allow", allow or tool, text=text).splitlines()[-1])
    if fail:
        assert "error" in reply or reply["result"]["isError"], reply
        return reply.get("result", {}).get("structuredContent")
    assert not reply["result"]["isError"], reply
    return reply["result"]["structuredContent"]


def find(label):
    return {r["tool"]["name"] for r in json.loads(raw("--find-tools", "app:"+label, "--json"))["matches"]}


with tempfile.TemporaryDirectory() as root:
    env = dict(os.environ, HOME=root, XDG_DATA_HOME=root)
    path = Path(root) / "agenticos" / "contacts.json"
    for label in ["office.contacts", "聯絡人", "Contacts", "連絡先", "연락처"]:
        assert {"contacts_query", "contacts_create", "contacts_update", "contacts_delete",
                "contacts_merge_preview", "contacts_merge"} <= find(label)
    initial = call()
    assert initial["total"] == 0 and not path.exists()
    person = dict(name="  陳靜雯 ", organization="木棉 Studio", favorite=True,
                  phone="02-2444 5678", email="hello+work@example.test", note="測試備註\n第二行")
    new = dict(revision=initial["revision"], contact=person)
    mcp("contacts_create", new, allow="contacts_query", fail=True)
    mcp("contacts_query", dict(op="contacts_create", **new), fail=True)
    call("contacts_create", contact=person, fail=True)
    for values in ({"name":"   "}, {"phone":"???"}, {"email":"a@b.test,b@b.test"},
                   {"email":"a@b.test\nBCC:x@y.test"}, {"note":"字"*513}, {"id":"other"}):
        call("contacts_create", **dict(new, contact={**person, **values}), fail=True)
    raw("--local-tool", "--check", "contacts_create", json.dumps(dict(request=json.dumps(new))))
    assert not path.exists()
    a = call("contacts_create", cli="--contacts-ui", **new)
    assert (path.stat().st_mode & 0o077) == 0
    one = mcp("contacts_query", dict(text="陳 studio 022444", favorites=True))
    assert one["total"] == 1 and "note" not in one["contacts"][0]
    assert call(text="測試備註")["total"] == 0
    record = mcp("contacts_query", dict(id=a["id"]))
    assert record["contact"]["name"] == "陳靜雯" and record["contact"]["note"] == person["note"]
    assert record["uri"] == "mailto:hello%2Bwork@example.test"
    prior = path.read_bytes()
    assert call("contacts_update", id=a["id"], **new)["error"] == "contacts_changed"
    assert call("contacts_delete", id=a["id"], revision="stale")["error"] == "contacts_changed"
    assert prior == path.read_bytes()
    b = mcp("contacts_create", dict(revision=a["revision"], contact=dict(name="林軒", phone="(02)2444-5678")))
    assert call(duplicates=True)["total"] == 2
    assert call(duplicates=True, favorites=True)["total"] == 1
    updated = mcp("contacts_update", dict(revision=b["revision"], id=b["id"],
                  contact=dict(name="林軒",email="Hello+Work@example.test")))
    assert call(duplicates=True)["total"] == 2
    assert call("contacts_update", cli="--contacts-ui", id=a["id"],
                contact=person,revision=a["revision"])["error"]=="contacts_changed"
    assert mcp("contacts_delete", dict(revision=updated["revision"], id=b["id"]))["deleted"]
    assert call(duplicates=True)["total"] == 0
    revision = call()["revision"]
    for i in range(19):
        added = call("contacts_create", contact={"name":f"Test {i:02d}"}, revision=revision)
        revision = added["revision"]
    first = json.loads(raw("--local-tool", "contacts_query", text='{"request":"{}"}'))
    assert first["total"] == 20 and len(first["contacts"]) == first["next_offset"] == 16
    call(offset=16, fail=True)
    last = mcp("contacts_query", dict(offset=16, revision=first["revision"]))
    assert last["next_offset"] is None and last["previous_offset"] == 0
    assert len({v["id"] for v in first["contacts"]+last["contacts"]}) == 20
    assert call(anchor=a["id"]) == last
    call("contacts_delete", revision=revision, id=a["id"])
    assert call(revision=revision, offset=16)["error"] == "contacts_changed"
    assert call()["total"] == 19
    # 沒有信箱或電話的兩個空值不算重複。同名也不能代替聯絡方式。
    assert not call(matches_for=first["contacts"][0]["id"])["contacts"]
    def create(**fields):
        return call("contacts_create", revision=call()["revision"], contact=fields)["id"]

    keep = create(name="王安", phone="0912-123-456", email="main@example.test", note="聯絡週一")
    other = create(name="小安", phone="0912 123 456", email="second@example.test",
                   organization="青木", favorite=True, note="週五遠端")
    email = create(name="王安", phone="+886912123456", email="Main@example.test")
    unrelated = create(name="王安", email="unrelated@example.test")
    matches = mcp("contacts_query", {"matches_for": keep})
    assert {c["id"] for c in matches["contacts"]} == {other, email}
    assert all(c["duplicate"] and "note" not in c for c in matches["contacts"])
    assert call(matches_for=keep, favorites=True)["total"] == 1
    call(matches_for=keep, id=other, fail=True)
    pair = dict(id=keep, other_id=other, revision=matches["revision"])
    preview = "contacts_merge_preview"
    merge = "contacts_merge"
    previous = path.read_bytes()
    initial_plan = mcp(preview, pair)
    assert not initial_plan["ready"] and initial_plan["result"] is None
    assert initial_plan["missing"] == initial_plan["conflicts"] == ["name", "email"]
    assert call(preview, **pair, choices={"name":"keep"})["missing"] == ["email"]
    assert call(preview, **dict(pair, other_id=email))["conflicts"] == ["phone"]
    for action in (preview, merge):
        call(action, id=keep, other_id=other, fail=True)
        for bad in (dict(other_id=keep), dict(other_id=unrelated), dict(other_id="missing"),
                    dict(choices={"favorite":"keep"}), dict(choices={"email":"invalid"}),
                    dict(result={"name":"偽造"})):
            call(action, **dict(pair, **bad), fail=True)
    call(merge, **pair, fail=True)
    call(merge, **pair, choices={"name":"keep"}, fail=True)
    resolved = dict(pair, choices={"name":"other","email":"keep"})
    mcp(merge, resolved, allow=preview, fail=True)
    mcp(preview, dict(op=merge, **resolved), fail=True)
    raw("--local-tool", "--check", merge, json.dumps(dict(request=json.dumps(resolved))))
    plan = mcp(preview, resolved)
    assert plan["ready"] and plan["result"] == dict(name="小安", phone="0912-123-456",
        email="main@example.test", favorite=True, organization="青木",
        note="聯絡週一\n\n週五遠端\n王安\nsecond@example.test")
    assert previous == path.read_bytes()
    create(name="期間更新")
    previous = path.read_bytes()
    for action in (preview, merge):
        assert mcp(action, resolved, fail=True)["error"] == "contacts_changed"
        assert call(action, **resolved)["error"] == "contacts_changed"
    assert previous == path.read_bytes()
    resolved["revision"] = call()["revision"]
    assert call(preview, **resolved)["result"] == plan["result"]
    merged = mcp(merge, resolved)
    assert merged["merged"] and merged["id"] == keep and merged["removed_id"] == other
    assert call(id=keep)["contact"] == dict(plan["result"], id=keep)
    call(id=other, fail=True)
    assert call(id=unrelated)["contact"]["name"] == "王安"
    assert call(id=keep)["uri"] == "mailto:main@example.test"
    assert mcp(merge, resolved, fail=True)["error"] == "contacts_changed"
    # 使用 UTF-16 計字。若超過容量，不可截斷原備註或動到任一筆。
    full = create(name="字數測試",phone="8888",note="🐦"*256)
    extra = create(name="字數測試",phone="8888",note="備註")
    pair = dict(id=full,other_id=extra,revision=call()["revision"])
    previous = path.read_bytes()
    assert call(preview, **pair)["note_too_long"]
    call(merge, **pair, fail=True)
    assert previous == path.read_bytes()
    pair["revision"] = call("contacts_update", id=extra,revision=pair["revision"],contact={"note":"🐦"*256})["revision"]
    assert call(preview, **pair)["ready"]
    assert call(merge, cli="--contacts-ui", **pair)["merged"]
    assert call(id=full)["contact"]["note"]=="🐦"*256
    for i in range(17):
        create(name=f"分機 {i:02d}", phone="8888")
    matches = call(matches_for=full)
    assert matches["total"]==17 and matches["next_offset"]==16
    assert len(call(matches_for=full,offset=16,revision=matches["revision"])["contacts"])==1
    path.write_text("{")
    call("contacts_create", **new, fail=True)
    assert path.read_text() == "{"
    print("聯絡人查詢、MCP 權限、欄位驗證、草稿、重複比對、合併預覽、備註容量、分頁、版本衝突及資料保護通過")
