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
