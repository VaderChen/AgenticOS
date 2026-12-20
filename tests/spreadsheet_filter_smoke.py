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
    nonblank = dict(blank,exclude=True)
    excluded = mcp("spreadsheet_read",book,dict(filter_range=dict(area,criteria=[north,nonblank])))
    assert [r["row"] for r in excluded["rows"]]==[i for i in range(3,62,2) if i%3]
    first = mcp("spreadsheet_read",book,dict(filter_range=dict(area,criteria=[north])))
    assert first["matches"]==30 and first["next_offset"]==28
    assert first["headers"]==["區域","狀態","業績"]
    assert first["rows"][0]==dict(row=3,cells=["北區","","6"])
    def read(**kw):
        return command("read",book,revision=revision,filter_range=dict(area,**kw))
    # 重算公式後比對，兩端皆包含。候選值忽略目前欄的條件。
    band = dict(column=3,min=10,max=20)
    result = mcp("spreadsheet_read",book,dict(filter_range=dict(area,criteria=[band,north],
                 sort=[dict(column=3,descending=True)])))
    assert [r["row"] for r in result["rows"]]==[9,7,5]
    assert read(criteria=[band])["matches"]==6
    assert read(criteria=[band],choices=1)["choices"]==[["北區",3],["南區",3]]
    assert len(read(criteria=[band,north],choices=3)["choices"])==30
    assert read(criteria=[dict(column=3,min=66)],offset=28)["rows"][0]["row"]==61
    assert read(criteria=[dict(column=3,max=4)])["matches"]==1
    assert read(criteria=[band],frequency=dict(column=1,mode="duplicate"))["matches"]==6
    for invalid in [dict(column=3),dict(column=3,min=2,max=1),dict(column=3,max="10"),
                    dict(column=3,values=["6"],min=0),dict(column=3,max=5,exclude=True),
                    dict(column=4,min=0),dict(column=3,min=None)]:
        command("read",book,fail=True,filter_range=dict(area,criteria=[invalid]))
    command("read",book,fail=True,filter_range=dict(area,criteria=[band,dict(column=3,values=["6"])]))
    mixed = [dict(sheet=0,row=i,column=3,input=v) for i,v in
             enumerate(["-2.5","=1-1","'=0",'="0"',"","TRUE","=1/0","=1/4"],2)]
    def numeric(**bounds):
        data=command("read",book,revision=revision,edits=mixed,
                     filter_range=dict(area,bottom=9,criteria=[dict(column=3,**bounds)]))
        return [r["row"] for r in data["rows"]]
    assert numeric(min=-2.5,max=0.25)==[2,3,9]
    assert numeric(min=0,max=0)==[3]
    assert numeric(max=-0.01)==[2]
    assert book.read_bytes()==original
    print("試算表數值範圍、公式、混合型別、候選、排序及 MCP 通過")
    assert read(criteria=[nonblank])["matches"]==40
    assert read(criteria=[nonblank],choices=2)["choices"]==[["",20],["完成",40]]
    assert read(criteria=[dict(nonblank,values=["","完成"])])["matches"]==0
    assert read(criteria=[dict(blank,exclude=False)])["matches"]==20
    command("read",book,fail=True,filter_range=dict(area,criteria=[dict(blank,exclude="true")]))
    # 候選清單最多列出 256 項，仍應納入未列出的值。
    extra = [dict(sheet=0,row=i,column=3,input=str(i)) for i in range(62,305)]
    def extended(**kw):
        return command("read",book,revision=revision,edits=extra,filter_range=dict(area,bottom=304,**kw))
    assert extended(choices=3)["clipped"]
    # 候選截斷後，比對仍要涵蓋末列。
    suffix=dict(column=3,text="04",operator="ends_with")
    result=extended(criteria=[suffix],sort=[dict(column=3,descending=True)])
    assert [r["row"] for r in result["rows"]]==[304,204,52,104], result["rows"]
    names=[dict(sheet=0,row=i,column=2,input=v) for i,v in
           enumerate(["北區ABC","ABc南區",'="abc"',"", "a.b", "ÅBC"],2)]
    def textual(operator,text,**opts):
        rule=dict(column=2,operator=operator,text=text,**opts)
        data=mcp("spreadsheet_read",book,dict(edits=names,revision=revision,
                 filter_range=dict(area,bottom=7,criteria=[rule])))
        return [r["row"] for r in data["rows"]]
    assert textual("contains","AbC")==[2,3,4]
    assert textual("starts_with","abc")==[3,4]
    assert textual("ends_with","ABC",exclude=True)==[3,5,6,7]
    assert textual("contains",".")==[6]
    assert textual("starts_with","å")==[7]
    assert read(criteria=[dict(column=1,text="北",operator="starts_with"),band])["matches"]==3
    assert read(criteria=[dict(column=1,text="北",operator="contains")],choices=1)["choices"]==[["北區",30],["南區",30]]
    for invalid in [dict(suffix,text=""),dict(suffix,operator="regex"),dict(suffix,values=["04"]),
                    dict(suffix,min=0),dict(suffix,exclude=1),dict(suffix,column=0)]:
        command("read",book,fail=True,filter_range=dict(area,criteria=[invalid]))
    assert book.read_bytes()==original
    print("試算表整欄文字條件、反選、候選截斷及 MCP 通過")
    last_row = extended(criteria=[dict(column=3,values=["4","6"],exclude=True)],offset=300)
    assert last_row["matches"]==301 and last_row["rows"][0]["row"]==304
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
    top = dict(column=3,mode="top",count=3)
    ranked = mcp("spreadsheet_read",book,dict(filter_range=dict(area,criteria=[north],rank=top)))
    assert [r["row"] for r in ranked["rows"]] == [57,59,61]
    assert [r["row"] for r in read(rank=top,sort=[desc])["rows"]] == [61,60,59]
    assert [r["row"] for r in read(rank=top,frequency=duplicate)["rows"]] == [58,59,61]
    assert [r["row"] for r in read(rank=dict(top,count=30),offset=28)["rows"]] == [60,61]
    assert [r["row"] for r in read(rank=dict(top,count=30),sort=[desc],offset=28)["rows"]] == [33,32]
    assert not read(rank=dict(top,column=1))["matches"]
    values = ["-5","=2-7","0","'100","", "4","4","=2+2","=TRUE()"]
    percent = dict(column=3,mode="top",percent=11)
    result = mcp("spreadsheet_read",book,dict(filter_range=dict(area,criteria=[north],rank=percent)))
    assert [r["row"] for r in result["rows"]] == [55,57,59,61]
    assert [r["row"] for r in read(rank=dict(percent,mode="bottom"),sort=[desc],offset=5)["rows"]] == [3,2]
    assert read(rank=dict(percent,percent=100))["matches"] == 60
    assert read(rank=dict(percent,column=1))["matches"] == 0
    assert [r["row"] for r in read(rank=dict(percent,percent=1))["rows"]] == [61]
    def boundary(mode,count=None,percent=None):
        size = dict(count=count) if percent is None else dict(percent=percent)
        return [r["row"] for r in command("read",book,revision=revision,edits=[
            dict(sheet=0,row=i,column=3,input=v) for i,v in enumerate(values,2)],
            filter_range=dict(area,bottom=10,rank=dict(column=3,mode=mode,**size)))["rows"]]
    assert boundary("top",1)==[7,8,9]
    assert boundary("bottom",1)==[2,3]
    assert boundary("bottom",10)==[2,3,4,7,8,9]
    assert boundary("top",percent=25)==[7,8,9]
    assert boundary("bottom",percent=40)==[2,3,4]
    assert boundary("bottom",percent=100)==[2,3,4,7,8,9]
    for invalid in [dict(top,percent=10),dict(column=3,mode="top"),
                    dict(percent,percent=0),dict(percent,percent=101),dict(percent,percent=2.5),
                    dict(top,count=0),dict(top,count=100001),dict(top,count=1.5),
                    dict(top,column=4),dict(top,mode="max"),dict(top,exclude=True)]:
        command("read",book,fail=True,filter_range=dict(area,rank=invalid))
    command("read",book,fail=True,filter_range=dict(area,rank=top,choices=1))
    print("最高與最低筆數及百分比、並列、重算、數值型別、條件交集與跨頁排序通過")
    # 以十萬列檢查無條件末頁與超出結果的位移。
    large = dict(area, right=1, bottom=100001, offset=99998)
    tail = command("read",book,revision=revision,filter_range=large)
    assert tail["matches"]==100000 and tail["next_offset"] is None
    assert [r["row"] for r in tail["rows"]]==[100000,100001]
    assert not read(criteria=[north],sort=[desc],offset=31)["rows"]
    # 主欄同值時須保留次要欄和原始列順序，包括頁面交界。
    keys = [dict(column=1),dict(column=2,descending=True)]
    expected = sorted(range(2,62),key=lambda i:(i%2==0,i%3==0))
    for offset in [0,1,27,28,29,32,55,56,60]:
        page=read(sort=keys,offset=offset)
        assert [r["row"] for r in page["rows"]]==expected[offset:offset+28]
    assert read(criteria=[north],frequency=dict(column=1,mode="duplicate"))["matches"]==30
    assert original==book.read_bytes()
    print("次數篩選、首筆保留、條件交集、空字串及跨頁排序通過")
    print("多欄排序、跨頁、日期、公式草稿、同值穩定與空白置後通過")
    print("CLI 與 MCP 篩選、空白、公式、候選值、草稿、跨頁、範圍和唯讀保護通過")
