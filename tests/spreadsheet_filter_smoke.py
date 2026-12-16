"""檢查跨頁篩選、全文搜尋、顯示值、版本與原檔保留。"""
from pathlib import Path
from tempfile import TemporaryDirectory
from spreadsheet_cycle_mcp import command, mcp

with TemporaryDirectory() as folder:
    book = Path(folder)/"業績.xlsx"
    edits = [dict(sheet=0,row=r,column=c,input=v) for r in range(1,62)
             for c,v in enumerate(["區域","狀態","業績"] if r==1 else
             ["北區" if r%2 else "南區","完成" if r%3 else "",f"={r}*2"],1)]
    command("save","-",book,edits=edits)
    original = book.read_bytes()
    revision = command("read",book)["revision"]
    area = dict(sheet=0,row=1,column=1,bottom=61,right=3)
    north = dict(column=1,values=["北區"])
    blank = dict(column=2,values=[""])
    first = mcp("spreadsheet_read",book,dict(filter_range=dict(area,criteria=[north])))
    assert first["matches"]==30 and first["next_offset"]==28
    assert first["headers"]==["區域","狀態","業績"]
    assert first["rows"][0]==dict(row=3,cells=["北區","","6"])
    def read(**kw):
        return command("read",book,revision=revision,filter_range=dict(area,**kw))
    last = read(offset=first["next_offset"],criteria=[north])
    assert [r["row"] for r in last["rows"]]==[59,61] and last["next_offset"] is None
    assert read(criteria=[north,blank])["matches"]==10
    assert read(criteria=[dict(column=1,values=["北區","南區"]),blank])["matches"]==20
    assert read(criteria=[north,blank],choices=1)["choices"]==[["北區",10],["南區",10]]
    assert read(criteria=[north],choices=2,query="完")["choices"]==[["完成",20]]
    assert read(criteria=[dict(column=3,values=["122"])])["rows"][0]["row"]==61
    draft = command("read",book,revision=revision,edits=[dict(sheet=0,row=61,column=1,input="南區")],
                    filter_range=dict(area,criteria=[north]))
    assert draft["matches"]==29
    for bad in [dict(right=33),dict(bottom=1),dict(choices=4),dict(criteria=[north,north]),dict(bottom=100001)]:
        command("read",book,fail=True,filter_range={**area,**bad})
    command("read",book,revision="stale",fail=True,filter_range=area)
    command("update",book,revision=revision,fail=True,filter_range=area)
    desc = dict(column=3,descending=True)
    order = [dict(column=1),desc]
    ranked = mcp("spreadsheet_read",book,dict(filter_range=dict(area,sort=order)))
    assert [r["row"] for r in ranked["rows"]]==list(range(61,6,-2))
    assert [r["row"] for r in read(sort=order,offset=28)["rows"][:4]]==[5,3,60,58]
    assert [r["row"] for r in read(sort=[desc],criteria=[north],offset=28)["rows"]]==[5,3]
    for direction in [False,True]:
        rank = [dict(column=2,descending=direction)]
        assert [r["row"] for r in read(sort=rank,offset=40)["rows"]]==list(range(3,62,3))
    for invalid in [[desc,desc],[dict(column=4)],[dict(column=1,descending="yes")]]:
        command("read",book,fail=True,filter_range=dict(area,sort=invalid))
    draft = command("read",book,revision=revision,edits=[dict(sheet=0,row=2,column=3,input="=500+500")],
                    filter_range=dict(area,sort=[desc]))
    assert draft["rows"][0]["row"]==2
    dates = ["=DATE(2025,12,31)","=DATE(2026,1,1)","=DATE(2024,10,15)",'=""']
    data = command("read",book,revision=revision,edits=[dict(sheet=0,row=i,column=3,input=v)
        for i,v in enumerate(dates,2)],filter_range=dict(area,sort=[desc],bottom=5))
    assert [r["row"] for r in data["rows"]]==[3,2,4,5], data
    duplicate = dict(column=2,mode="duplicate")
    single = dict(column=3,mode="unique")
    freq = mcp("spreadsheet_read",book,dict(filter_range=dict(area,frequency=duplicate)))
    assert freq["matches"]==40 and freq["rows"][0]["row"]==2 and freq["next_offset"]==28
    assert read(frequency=duplicate,criteria=[north])["matches"]==20
    assert [r["row"] for r in read(frequency=single,offset=56)["rows"]]==[58,59,60,61]
    assert read(frequency=single,sort=[desc],offset=59)["rows"][0]["row"]==2
    patch = [dict(sheet=0,row=i,column=3,input=v) for i,v in enumerate(["=1+1","2",'=""',"7"],2)]
    def subset(mode,**extra):
        return command("read",book,revision=revision,edits=patch,
            filter_range=dict(area,bottom=5,frequency=dict(column=3,mode=mode),**extra))["rows"]
    assert [r["row"] for r in subset("duplicate")]==[2,3]
    assert [r["row"] for r in subset("unique")]==[5]
    assert [r["row"] for r in subset("unique",criteria=[north])]==[3,5]
    for invalid in [dict(column=4,mode="unique"),dict(column=2,mode="all"),dict(column=1)]:
        command("read",book,fail=True,filter_range=dict(area,frequency=invalid))
    assert original==book.read_bytes()
    print("次數篩選、首筆保留、條件交集、空字串及跨頁排序通過")
    print("多欄排序、跨頁、日期、公式草稿、同值穩定與空白置後通過")
    print("CLI 與 MCP 篩選、空白、公式、候選值、草稿、跨頁、範圍和唯讀保護通過")
