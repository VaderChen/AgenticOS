"""在拋棄式 Linux 帳號測試壓縮、逐頁列舉、驗證、解壓與來源變更。"""
import json,subprocess,sys,tempfile,zipfile,tarfile,os
from pathlib import Path
exe=sys.argv[1]
assert os.getuid()!=0
def run(*args,ok=True):
    r=subprocess.run([exe,*args],capture_output=True,timeout=15,text=True)
    assert (r.returncode==0)==ok,(args,r.stdout,r.stderr)
    return r.stdout.rstrip("\n")
def files(*args,**kw):
    return run("--files",*args,**kw)
assert "host_archive_list" in run("--find-tools","app:utilities.archive")
with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp)
    dest=root/"目的地"
    dest.mkdir()
    folder=root/"報表"
    folder.mkdir()
    for i in range(37):
        (folder/f"資料 {i}.txt").write_text("內容"+str(i))
    packed=Path(files("zip",folder))
    assert packed.is_file() and packed.suffix==".zip"
    assert Path(files("zip",folder))!=packed
    assert files("--ui","open",packed).startswith("H\tz\t")
    info=json.loads(files("archive-list-json",packed))
    rev=info["revision"]
    assert info["name"]==packed.name
    assert json.loads(run("--local-tool","host_archive_list",json.dumps(dict(path=str(packed),start="0",revision=""))))==info
    more=json.loads(files("archive-list-json",packed,str(info["next_start"]),rev))
    assert more["next_start"] is None and more["start"]==len(info["entries"])
    report=json.loads(files("archive-test",packed))
    assert report["checked_entries"]==info["total"] and report["revision"]==rev
    assert json.loads(run("--local-tool","host_archive_verify",json.dumps(dict(path=str(packed)))))==report
    output=Path(files("archive-extract-to",packed,rev,"all",dest))
    assert output.parent==dest and len(list(output.glob("*.txt")))==37
    saved=output/"資料 0.txt"
    saved.write_text("保留")
    assert Path(files("archive-extract-to",packed,rev,"all",dest))!=output and saved.read_text()=="保留"
    item=next(x for x in more["entries"] if x["kind"]=="f")
    one=Path(files("archive-extract-to",packed,rev,str(item["index"]),dest))
    assert one.read_bytes()==(root/item["name"]).read_bytes()
    with packed.open("ab") as f:f.write(b"changed")
    before=set(dest.iterdir())
    files("archive-extract-to",packed,rev,"all",dest,ok=False)
    assert set(dest.iterdir())==before
    files("archive-preview",packed,"0",rev,ok=False)
    textzip=root/"預覽.zip"
    with zipfile.ZipFile(textzip,"w") as f:
        f.writestr("中文.txt","甲"*3000)
        f.writestr("data",b"abc\0xyz")
        f.writestr("dir/","")
        f.writestr("invalid",b"\xff")
        f.writestr("exact","a"*8192)
    stamp=json.loads(files("archive-list-json",textzip))["revision"]
    root_before=set(root.iterdir())
    data=json.loads(files("archive-preview",textzip,"0",stamp))
    assert data["text"]=="甲"*2730 and data["truncated"]
    assert not json.loads(files("archive-preview",textzip,"4",stamp))["truncated"]
    for index in ("1","2","3","5"):
        files("archive-preview",textzip,index,stamp,ok=False)
    assert set(root.iterdir())==root_before
    bad=root/"escape.zip"
    with zipfile.ZipFile(bad,"w") as f:f.writestr("../outside.txt","bad")
    version=json.loads(files("archive-list-json",bad))["revision"]
    files("archive-extract-to",bad,version,"all",dest,ok=False)
    assert set(dest.iterdir())==before and not (root/"outside.txt").exists()
    for mode,suffix in [("w",".tar"),("w:gz",".tgz")]:
        tar=root/("sample"+suffix)
        with tarfile.open(tar,mode) as f:f.add(folder/"資料 2.txt",arcname="備份.txt")
        version=json.loads(files("archive-list-json",tar))["revision"]
        assert Path(files("archive-extract-to",tar,version,"all",dest)).read_text()=="內容2"
    print("ZIP、TAR、TGZ、分頁、驗證、同名保留、路徑邊界、版本核對、檔案總管及本機工具通過")
    assert "host_archive_search" in run("--find-tools","app:utilities.archive")
    for suffix in [".zip",".tar",".tgz"]:
        path=root/("跨頁"+suffix)
        names=["報表/%02d %s.Txt"%(i,"工作" if i%2 else "附件") for i in range(59)]
        if suffix==".zip":
            with zipfile.ZipFile(path,"w") as z:
                for i,name in enumerate(names):z.writestr(name,str(i))
        else:
            source=root/"source"
            with tarfile.open(path,"w:gz" if suffix==".tgz" else "w") as t:
                for i,name in enumerate(names):
                    source.write_text(str(i))
                    t.add(source,arcname=name)
        query=" 工作.tXT"
        first=json.loads(files("archive-search-json",path,query))
        assert first["total"]==29 and first["next_start"]==24
        revision=first["revision"]
        last=json.loads(files("archive-search-json",path,query,"24",revision))
        row=last["entries"][0]
        args=dict(path=str(path),revision=revision,index=str(row["index"]))
        result=json.loads(run("--local-tool","host_archive_preview",json.dumps(args)))
        assert result["text"]==str(row["index"]) and result["entry"]==row
        assert last["next_start"] is None and last["start"]==24
        assert [e["index"] for e in first["entries"]+last["entries"]]==list(range(1,59,2))
        for start,page in [(0,first),(24,last)]:
            args=dict(path=str(path),query=query,start=str(start),revision=revision if start else "")
            assert json.loads(run("--local-tool","host_archive_search",json.dumps(args)))==page
        saved=files("archive-extract-to",path,revision,str(last["entries"][0]["index"]),dest)
        assert Path(saved).read_text()=="49"
        subset=Path(files("archive-extract-to",path,revision,"49,1,7",dest))
        assert sorted(p.read_text() for p in subset.rglob("*.Txt"))==["1","49","7"]
        before=set(dest.iterdir())
        for invalid in ("1,1","2,","1,60",",".join(map(str,range(65)))):
            files("archive-extract-to",path,revision,invalid,dest,ok=False)
            assert set(dest.iterdir())==before
        assert json.loads(files("archive-search-json",path,"不存在"))["total"]==0
        with path.open("ab") as f:f.write(b"changed")
        files("archive-search-json",path,query,"24",revision,ok=False)
print("ZIP、TAR、TGZ 跨頁搜尋、原始索引解壓、MCP 及版本檢查通過")
