"""核對大量同值列、左右互換、分頁及本機 MCP。"""
import json
import subprocess
import sys

def run(*flags, data=""):
    return subprocess.check_output([sys.argv[1], *flags], text=True, input=data, timeout=15)

def compare(request):
    return json.loads(run("--compare-lists", "-", data=json.dumps(request)))

q = dict(left="id\n" + "甲\n"*10 + "\n" + "甲\n"*12 + "乙\n丙",
         right="id\n" + "甲\n"*10 + "丙\n丁", left_header=True, right_header=True,
         limit=1, filter="unmatched", largest_gap_first=True)
r = compare(q)
assert r["unmatched"] == [13, 1] and r["matched"] == 3 and r["next_offset"] == 1
assert r["items"][0]["lines"] == [list(range(2,10))]*2
assert r["items"][0]["unmatched_lines"] == [list(range(13,21)), []]
assert compare(dict(q, left=q["right"], right=q["left"]))["items"][0]["unmatched_lines"] == [[], list(range(13,21))]
assert compare(dict(q, offset=1))["items"][0]["unmatched_lines"] == [[25], []]
last = compare(dict(q, offset=2))
assert last["next_offset"] is None and last["items"][0]["unmatched_lines"] == [[], [13]]
assert "unmatched_lines" not in compare(dict(q, filter="different"))["items"][0]
assert compare(dict(left="a\n"*50000,right="a\n"*49999,filter="unmatched"))["items"][0]["unmatched_lines"] == [[50000], []]
def verify_mcp(q,r):
    call = dict(name="compare_lists", arguments=dict(request=json.dumps(q)))
    for deferred in (False, True):
        msgs = [dict(id=1, method="initialize", params=dict(protocolVersion="2025-11-25")),
                dict(method="notifications/initialized"),
                dict(id=2, method="tools/call", params=dict(name="agenticos.call", arguments=call) if deferred else call)]
        wire = "".join(json.dumps(dict(jsonrpc="2.0", **msg))+"\n" for msg in msgs)
        result = run("--mcp", "--allow", "compare_lists", *(["--defer-tools"] if deferred else []), data=wire)
        assert json.loads(result.splitlines()[-1])["result"]["structuredContent"] == r

verify_mcp(q,r)
detail=dict(q,unmatched_side='left',largest_gap_first=False,limit=10)
first=compare(detail)
assert [v['line'] for v in first['rows']]==list(range(13,23))
assert first['next_offset']==10 and first['matched']==13
verify_mcp(detail,first)
last=compare(dict(detail,offset=10))
assert [v['line'] for v in last['rows']]==[23,24,25] and last['next_offset'] is None
source=dict(left='\ufeffid\tdata\r\nA\t1\r\nB\t2\r\na\t=3\r\n', right='a\t4\nC\t5',left_header=True,
            ignore_case=True,filter='unmatched',unmatched_side='left')
assert compare(source)['rows']==[dict(line=3,text='B\t2'),dict(line=4,text='a\t=3')]
assert compare(dict(source,unmatched_side='right'))['rows']==[dict(line=2,text='C\t5')]
long=dict(source,left='id\n'+'X\t'+'y'*8000+'\nZ\t'+'x'*8000)
assert compare(long)['next_offset']==1
assert compare(dict(long,offset=1))['next_offset'] is None
for bad in (dict(source,filter='all'),dict(source,largest_gap_first=True),dict(source,left='id\nX\t'+'z'*13000)):
    proc=subprocess.run([sys.argv[1],'--compare-lists','-'],input=json.dumps(bad),text=True,capture_output=True)
    assert proc.returncode and not proc.stdout
print("五萬列清單、重複配對、原始列號、互換、分頁、直接與延遲 MCP 通過")

pairs = dict(left="\ufeffid\tdata\r\n A \t=3\r\nB\t4\r\n\r\na\t5\r\na\t6",
             right="data\tid\n@note\tb\nX\tA\nY\ta\nZ\tc", right_column=2,
             left_header=True, right_header=True, ignore_case=True, filter="paired", limit=2)
first=compare(pairs)
assert first["rows"]==[dict(left_line=2,right_line=3),dict(left_line=3,right_line=2)]
assert first["matched"]==3 and first["unmatched"]==[1,1] and first["next_offset"]==2
verify_mcp(pairs,first)
detail=dict(pairs,include_text=True)
assert compare(detail)["rows"][0]==dict(left_line=2,right_line=3,left_text=" A \t=3",right_text="X\tA")
last=compare(dict(detail,offset=2))
assert last["rows"]==[dict(left_line=5,right_line=4,left_text="a\t5",right_text="Y\ta")]
assert last["next_offset"] is None
verify_mcp(dict(detail,offset=2), last)
multi=dict(left="X\tAB\nAB\tX",right="X\tAB\nAB\tX",left_columns=[1,2],right_columns=[2,1],filter="paired")
assert compare(multi)["rows"]==[dict(left_line=1,right_line=2),dict(left_line=2,right_line=1)]
assert compare(dict(left="a",right="b",filter="paired"))["rows"]==[]
many=dict(left="X\n"*50000,right="X\n"*50000,filter="paired",offset=49999)
assert compare(many)["rows"]==[dict(left_line=50000,right_line=50000)]
wide=dict(left=("X\t"+"x"*4000+"\n")*2,right=("X\t"+"y"*4000+"\n")*2,filter="paired",include_text=True)
assert compare(wide)["next_offset"]==1 and compare(dict(wide,offset=1))["next_offset"] is None
for bad in (dict(pairs,largest_gap_first=True),dict(pairs,unmatched_side="right"),
            dict(detail,filter="both"),dict(wide,left="X\t"+"x"*10000)):
    proc=subprocess.run([sys.argv[1],"--compare-lists","-"],input=json.dumps(bad),text=True,capture_output=True)
    assert proc.returncode and not proc.stdout
print("五萬列一對一配對、原文選取、容量限制、跨欄與 MCP 通過")

flow = dict(calls=[dict(name="compare_lists", arguments=dict(request=json.dumps(pairs)),
                        collect=dict(pointer="/rows",each={"A":"/left_line","B":"/right_line"},max_pages=2))],
            outputs={"pairs":dict(pointer="/items", **{"from":0})})
report = json.loads(run("--local-tool","--calculate-flow",data=json.dumps(flow)))
assert report["ok"] and report["result"]["pairs"] == [{"A":2,"B":3},{"A":3,"B":2},{"A":5,"B":4}], report
print("Agent 跨頁收集兩側列號通過")

clean=dict(left="\ufeff訂單\t品號\t備註\r\nA\t01\t舊\r\n\r\nB\t02\t=3\r\na\t01\t新\r\nA\t02\t備\r\n",
           right="01\ta\t甲\n02\tB\t乙\n01\tA\t丙",left_columns=[1,2],right_columns=[2,1],
           left_header=True,ignore_case=True,filter="retained",source_side="left",limit=2)
current=compare(clean)
assert current['rows']==[dict(line=i,kept_line=i) for i in (2,4)] and current['next_offset']==2
assert compare(dict(clean,offset=2))['rows']==[dict(line=6,kept_line=6)]
verify_mcp(clean,current)
for side,expected in [('left',[(2,5,'A\t01\t舊')]),('right',[(1,3,'01\ta\t甲')])]:
    query=dict(clean,filter='discarded',source_side=side,keep='last',include_text=True)
    result=compare(query)
    assert result['rows']==[dict(line=i,kept_line=k,text=text) for i,k,text in expected]
    verify_mcp(query,result)
assert compare(dict(clean,keep='last',include_text=True))['rows']==[
    dict(line=4,kept_line=4,text="B\t02\t=3"),dict(line=5,kept_line=5,text="a\t01\t新")]
large=dict(left='x\n'*50000,right='',filter='discarded',source_side='left',keep='last',offset=49998)
assert compare(large)['rows']==[dict(line=49999,kept_line=50000)]
assert compare(dict(large,filter='retained',offset=0))['rows']==[dict(line=50000,kept_line=50000)]
assert compare(dict(large,source_side='right'))['matched']==0
for bad in (dict(clean,source_side=None),dict(clean,keep='any'),dict(clean,filter='all'),
            dict(clean,unmatched_side='left'),dict(clean,largest_gap_first=True),
            dict(large,left='X\t'+'z'*13000,include_text=True,filter='retained',offset=0)):
    proc=subprocess.run([sys.argv[1],"--compare-lists","-"],input=json.dumps(bad),text=True,capture_output=True)
    assert proc.returncode and not proc.stdout
print("去重首末筆、保留與排除、跨欄、原文保護、五萬列和兩種 MCP 模式通過")

# 交錯重複、跳過空行與多頁結果。首末筆都應讓保留和排除列剛好覆蓋所有有效列。
lines = [str(i%19)+'\t'+str(i) if i%13 else '' for i in range(201)]
valid = [i for i,s in enumerate(lines,1) if s]
for keep in ['first','last']:
    chosen = {lines[i-1].split('\t')[0]:i for i in (reversed(valid) if keep=='first' else valid)}
    seen = []
    for mode in ['retained','discarded']:
        req=dict(left='',right='\n'.join(lines),source_side='right',filter=mode,keep=keep,limit=17)
        rows=[]
        while True:
            result=compare(req)
            rows.extend(result['rows'])
            if result['next_offset'] is None:break
            assert result['next_offset']==len(rows)
            req['offset']=len(rows)
        assert len(rows)==result['matched']
        assert [row['line'] for row in rows]==sorted(row['line'] for row in rows)
        for row in rows:
            line=row['line']
            assert row['kept_line']==chosen[lines[line-1].split('\t')[0]]
            assert (line==row['kept_line'])==(mode=='retained')
            seen.append(line)
    assert sorted(seen)==valid
print('交錯重複的首末筆跨頁一致，所有有效列均只出現一次')
