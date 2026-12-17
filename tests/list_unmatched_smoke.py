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
