"""限定拋棄式 Linux 容器的空白桌面帳號。"""
import json,os,sys,subprocess
from pathlib import Path
assert os.getenv("AOS_TRASH_FIXTURE")=="1" and os.getuid()!=0 and Path.home()==Path('/tmp')
exe=sys.argv[1]
def run(*args):
    return subprocess.check_output([exe,*args],text=True,timeout=10)
root=Path.home()/".local/share/Trash"
root.mkdir(mode=0o700,parents=True)
for part in ("files","info"):
    (root/part).mkdir(mode=0o700)
rows=[]
for i in range(177):
    path=f"/tmp/{'報表' if i%3 else '其他'}/File{i:03}.TXT"
    day=i%7+1
    (root/"files"/str(i)).touch()
    (root/"info"/f"{i}.trashinfo").write_text(f"[Trash Info]\nPath={path}\nDeletionDate=2025-01-{day:02}T12:00:00\n")
    rows.append((-day,Path(path).name,path))
for q in ['報表','file','no-such-match']:
    matches=[r for r in sorted(rows) if q in r[2].lower()]
    for start in (0,7,29,122,999):
        result=json.loads(run("--files","trash-search",q,str(start),"--json"))
        assert result["total"]==len(matches)
        assert [e["name"] for e in result["entries"]]==[r[1] for r in matches[start:start+8]]
        assert result["next_start"]==(start+8 if start+8<len(matches) else None)
        local=run("--local-tool","host_trash_search",json.dumps(dict(query=q,start=str(start))))
        assert json.loads(local)==result
    lines=run("--files","--ui","trash-search-v1","12",q).splitlines()
    assert lines[0].split("\t")[2]==str(len(matches))
    assert [r.split("\t")[3] for r in lines[1:]]==[r[1] for r in matches[12:36]]
assert len(list((root/"files").iterdir()))==177
print("垃圾桶搜尋、路徑、排序、分頁及本機工具一致")

from datetime import date, timedelta

def query(text,offset=0):
    return json.loads(run("--files","trash-search",text,str(offset),"--json"))

def mcp(text,start=0):
    calls=[
        dict(id=1,method="initialize",params=dict(protocolVersion="2025-11-25")),
        dict(method="notifications/initialized"),
        dict(id=2,method="tools/call",params=dict(name="host_trash_search",
             arguments=dict(query=text,start=str(start))))
    ]
    data="".join(json.dumps(dict(jsonrpc="2.0",**c))+"\n" for c in calls)
    lines=subprocess.check_output([exe,"--mcp","--allow","host_trash_search"],text=True,input=data,timeout=10)
    result=json.loads(lines.splitlines()[-1])["result"]
    assert not result["isError"],result
    return result["structuredContent"]

criteria="KIND:file deleted:2025-01-03..2025-01-05 報表"
matches=[r for r in sorted(rows) if -5<=r[0]<=-3 and "報表" in r[2]]
assert len(matches)>24
ids=[]
for start in range(0,len(matches),8):
    result=query(criteria,start)
    assert result==mcp(criteria,start)
    assert result["total"]==len(matches)
    assert [e["original_path"] for e in result["entries"]]==[r[2] for r in matches[start:start+8]]
    ids.extend(e["id"] for e in result["entries"])
assert query("deleted:<2025-01-03")["total"]==sum(r[0]>-3 for r in rows)
assert query("deleted:2025-01-07..")["total"]==sum(r[0]==-7 for r in rows)

def selection(op,*args):
    lines=run("--files","--ui","trash-search-"+op,criteria,*args).splitlines()
    assert lines[0]=="N\t"+str(len(lines)-1)
    return [bytes.fromhex(k).decode() for k in lines[1:]]

assert selection("select")==ids
assert selection("select",ids[4],ids[4])==[ids[4]]
other=query("kind:file 其他")["entries"][0]["id"]
assert run("--files","--ui","trash-search-select",criteria,other,ids[4]).startswith("E\t")
assert selection("select",ids[-1],ids[6])==ids[6:]
assert selection("inverse",ids[2],ids[8])==[k for k in ids if k not in (ids[2],ids[8])]
for bad in ["deleted:2023-02-29","deleted:last0d","deleted:2025-01-07..2025-01-02",
            "kind:folder kind:link","deleted:unknown deleted:today","kind:bad","text:"]:
    assert run("--files","--ui","trash-search-v1","0",bad)=="E\tsearch_criteria\n"
    assert subprocess.run([exe,"--files","trash-search",bad,"--json"],
                          capture_output=True,timeout=10).returncode!=0

def add(name,path,stamp):
    (root/"info"/(name+".trashinfo")).write_text(f"[Trash Info]\nPath={path}\nDeletionDate={stamp}\n")
    return root/"files"/name

today=date.today()
add("folder","/tmp/報表 年度",f"{today}T00:00:00").mkdir()
add("link","/tmp/報表 連結",f"{today-timedelta(days=1)}T23:59:59").symlink_to("missing")
add("leap","/tmp/Kind:file  報表","2024-02-29T23:59:59").touch()
add("literal","/tmp/notes deleted:today","2024-02-29T00:00:00").touch()
add("unknown","/tmp/無時間","invalid").touch()
(root/"files"/"orphan").touch()
os.mkfifo(add("pipe","/tmp/管線","2020-03-02T18:24:59"))
assert query("kind:folder deleted:today 報表")["entries"][0]["kind"]=="directory"
assert query("deleted:yesterday kind:link 報表")["entries"][0]["kind"]=="symlink"
assert query("kind:other")["entries"][0]["name"]=="管線"
assert query("deleted:2024-02-29")["total"]==2
assert query("text:kind:file  報表")["total"]==1
assert query("kind:file text:kind:file  報表")["total"]==1
assert query("notes deleted:today")["total"]==1
assert query("deleted:unknown")["total"]==2
assert query("deleted:unknown 無時間")["entries"][0]["deleted_at_local"] is None
assert query("deleted:>=1900-01-01")["total"]==182
assert mcp("deleted:unknown")==query("deleted:unknown")
print("移入日期、類型、未知日期、閏日、時間界線、原文、失效連結、跨頁反選與 MCP 一致")
for i in range(1025):
    (root/"files"/f"untracked-{i}").touch()
for op in ["select","inverse"]:
    args=[] if op=="select" else [ids[0]]
    assert run("--files","--ui","trash-search-"+op,"deleted:unknown untracked",*args)=="E\tselection_limit\n"
assert query("deleted:unknown untracked")["total"]==1025
assert len(list((root/"files").iterdir()))==184+1025
print("全選與反選超出上限時不回傳部分結果，所有測試項目仍在垃圾桶")
prefix="deleted:unknown untracked"
first=query(prefix)["entries"][0]["id"]
last=query(prefix,1024)["entries"][0]["id"]
assert run("--files","--ui","trash-search-select",prefix,last,first)=="E\tselection_limit\n"
offset=query(prefix,1)["entries"][0]["id"]
batch=run("--files","--ui","trash-search-select",prefix,last,offset).splitlines()
assert batch[0]=="N\t1024" and len(batch)==1025
assert bytes.fromhex(batch[1]).decode()==offset and bytes.fromhex(batch[-1]).decode()==last
print("同一端點、跨篩選拒絕、反向跨頁、1,024 筆邊界、1,025 筆超限通過")
