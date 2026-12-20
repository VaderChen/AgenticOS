"""核對表格欄序、分頁、資料界限、CLI 與本機 Agent。"""
import json
import subprocess
import sys

binary = sys.argv[1]
data = dict(before='\ufeffID,Part,Qty,Memo\r\n01,A,3,"x,y"\r\n01,B,2,"a""b"\r\n03,A,4,',
            after='Memo,Qty,Part,ID\n"a""b",2,B,01\n"z\nx",03,A,01\n,9,C,04', keys=['ID', 'Part'])


def run(args, value, valid=True):
    out = subprocess.run([binary, *args], input=json.dumps(value, ensure_ascii=False), text=True,
                         capture_output=True, timeout=10)
    assert (out.returncode == 0) == valid, out
    if valid:
        return json.loads(out.stdout)


def cli(request, valid=True):
    return run(['--table-compare', '-'], request, valid)


expected = cli(data)
assert expected['summary'] == dict(added=1, removed=1, changed=1, unchanged=1)
assert expected['changes'][0] == dict(kind='changed', key=['01', 'A'], fields=['Qty', 'Memo'],
                                     before=['01','A','3','x,y'], after=['01','A','03','z\nx'])
assert [x['kind'] for x in expected['changes']] == ['changed', 'removed', 'added']
for i in range(3):
    page = cli(dict(data, offset=i, limit=1))
    assert page['changes'] == expected['changes'][i:i+1]
    assert page['next_offset'] == (i+1 if i<2 else None)
    filtered = cli(dict(data, filter=expected['changes'][i]['kind']))
    assert filtered['changes'] == page['changes'] and filtered['summary'] == expected['summary']
assert cli(dict(before='k\tv\n01\t0',after='v\tk\n0\t01',keys=['k'],format='tsv'))['matched'] == 0
for bad in [dict(keys=[]),dict(keys=['Part']),dict(keys=['ID']),dict(keys=['ID','ID']),
            dict(after='ID,Part,Qty,Memo\n,1,9,x'),dict(before='ID,ID,Qty,Memo'),dict(after='X'),
            dict(after='ID,Part,Qty,Memo\n1,2'),dict(before='ID,Part,Qty,Memo\n"a'),
            dict(format='json'),dict(limit=0),dict(offset=-1),dict(filter='x'),dict(before='a'*65536)]:
    cli(dict(data,**bad),False)
# 長欄名會在每筆 fields 內重複，應在位元組上限前分頁，不漏資料。
header='id,'+'x'*1000+'\n'
many=dict(before=header+''.join(f'{i},a\n' for i in range(100)),
          after=header+''.join(f'{i},b\n' for i in range(100)),keys=['id'],limit=100)
first=cli(many)
assert 0<first['next_offset']<100
second=cli(dict(many,offset=first['next_offset']))
assert [int(x['key'][0]) for x in first['changes']+second['changes']] == list(range(100))
# 兩份來源有不同備註欄，且欄序不同。非指定欄不能出現在任何一種異動中。
scope = dict(before='ID,private,Qty,Part,Stamp\n01,secret,3,A,old\n01,x,2,B,old\n02,x,4,A,old',
             after='Part,Qty,Stamp,ID,extra\nA,03,new,01,y\nB,2,new,01,y\nC,1,new,03,y',
             keys=['Part','ID'],compare_columns=['Qty'])
projected = cli(scope)
assert projected['columns'] == ['ID','Qty','Part'] and projected['keys'] == ['Part','ID']
assert projected['summary'] == expected['summary']
assert projected['changes'] == [
    dict(kind='changed', key=['A','01'], fields=['Qty'], before=['01','3','A'], after=['01','03','A']),
    dict(kind='removed', key=['A','02'], fields=[], before=['02','4','A'], after=None),
    dict(kind='added', key=['C','03'], fields=[], before=None, after=['03','1','C'])]
assert cli(dict(scope, compare_columns=['Stamp','Qty']))['summary']['changed'] == 2
assert cli(dict(scope, limit=1, offset=1))['changes'] == projected['changes'][1:2]
assert cli(dict(scope, filter='added'))['changes'] == projected['changes'][2:]
for bad in [[], ['ID'], ['Qty','Qty'], ['private'], ['extra'], ['absent']]:
    cli(dict(scope, compare_columns=bad),False)
cli(dict(scope,keys=['ID']),False)
cli(dict(scope,after=scope['after']+',unexpected'),False)
assert cli(dict(before='ID\tQ\tn\n01\t0\tA',after='Q\tID\n0\t01',keys=['ID'],format='tsv',
                compare_columns=['Q']))['matched']==0
args=dict(request=json.dumps(data))
call=dict(name='table_compare',arguments=args)
assert run(['--local-tool','table_compare'],args)==expected
flow=dict(calls=[dict(call,expect=[dict(pointer='/summary/changed',equals=1),dict(pointer='/changed_counts/2',equals=1)]),
                 dict(name='text_stats',arguments={'text':{'from':0,'pointer':'/changes/0/after/3'}})])
assert run(['--local-tool','--calculate-flow'],flow)['result']['lines']==2
msgs=[dict(id=1,method='initialize',params=dict(protocolVersion='2025-11-25')),
      dict(method='notifications/initialized'),dict(id=2,method='tools/call',params=call)]
raw=subprocess.check_output([binary,'--mcp','--allow','table_compare'],text=True,
                            input=''.join(json.dumps(dict(m,jsonrpc='2.0'))+'\n' for m in msgs),timeout=8)
assert json.loads(raw.splitlines()[-1])['result']['structuredContent']==expected,raw[-350:]
raw=subprocess.check_output([binary,'--mcp','--desktop-agent'],text=True,
                            input=''.join(json.dumps(dict(m,jsonrpc='2.0'))+'\n' for m in msgs),timeout=8)
assert json.loads(raw.splitlines()[-1])['result']['structuredContent']==expected,raw[-350:]
assert run(['--local-tool','--run-prompt','table-review','-'],args)['results'][0]['result']==expected
assert b'cli.table_compare' in subprocess.check_output([binary,'--find-tools','app:office.table-compare'])
selected_args = dict(request=json.dumps(scope))
assert run(['--local-tool','--run-prompt','table-review','-'],selected_args)['results'][0]['result']==projected
call['arguments']=selected_args
raw=subprocess.check_output([binary,'--mcp','--allow','table_compare'],text=True,
                            input=''.join(json.dumps(dict(m,jsonrpc='2.0'))+'\n' for m in msgs),timeout=8)
assert json.loads(raw.splitlines()[-1])['result']['structuredContent']==projected
assert expected['changed_counts']==[0,0,1,1]
pairs=dict(before='ID,Qty,Memo\n01,2,A\n02,1,B\n03,4,C\n04,1,D',
           after='Memo,ID,Qty\nX,01,3\nB,02,3\nC,03,4\nE,05,9',keys=['ID'])
query=dict(pairs,changed_column='Memo')
memo=cli(query)
assert memo['matched']==1 and memo['changes'][0]['fields']==['Qty','Memo']
assert memo['changed_counts']==[0,2,1] and memo['summary']==dict(changed=2,added=1,removed=1,unchanged=1)
for i in range(2):
    qty=cli(dict(pairs,changed_column='Qty',filter='changed',limit=1,offset=i))
    assert qty['matched']==2 and qty['changed_counts']==memo['changed_counts']
    assert qty['changes'][0]['key']==['01' if i==0 else '02']
    assert qty['next_offset']==(1 if i==0 else None)
for bad in [dict(filter='added'),dict(filter='removed'),dict(changed_column='ID'),
            dict(changed_column='missing'),dict(changed_column=2),dict(compare_columns=['Qty'])]:
    cli(dict(query,**bad),False)
wide=','.join(map(str,range(64)))+'\n'+'x,'*63
assert cli(dict(before=wide+'A',after=wide+'B',keys=['0'],changed_column='63'))['changed_counts']==[0]*63+[1]
call['arguments']=dict(request=json.dumps(query))
raw=subprocess.check_output([binary,'--mcp','--allow','table_compare'],text=True,
                            input=''.join(json.dumps(dict(m,jsonrpc='2.0'))+'\n' for m in msgs),timeout=8)
assert json.loads(raw.splitlines()[-1])['result']['structuredContent']==memo
print('表格比對、分頁、複合識別欄、MCP 與結果串接通過')

# 容差按欄設定，保留原始值和識別欄，非十進位文字不轉成數字。
money=dict(before='ID,Amount,Qty\n01,9007199254740993.00,03\n1,-0.005,1\n2,0.01,\n3,N/A,3\n4,1e2,0',
           after='Qty,Amount,ID\n3,9007199254740993.01,01\n1,+0.005,1\n0,0.020000000001,2\n3,,3\n0,100,4',
           keys=['ID'],tolerances={'Amount':'0.01','Qty':'0'})
result=cli(money)
assert result['summary']==dict(unchanged=2,changed=3,added=0,removed=0)
assert result['tolerances']==money['tolerances'] and result['changed_counts']==[0,3,1]
assert result['changes'][0]['after']==['2','0.020000000001','0']
assert cli(dict(money,changed_column='Qty'))['changes']==result['changes'][:1]
assert cli(dict(money,compare_columns=['Amount'],tolerances={'Amount':'0.01'},limit=1))['next_offset']==1
assert cli(dict(money,tolerances={}))['matched']==5
for rules in [{'ID':'0'}, {'x':'1'}, {'Amount':0}, {'Qty':'-0.1'}, {'Qty':'+1'}, {'Qty':' 1'},
              {'Qty':'1.'},{'Qty':'1e0'},{'Qty':'0.0000000000001'},{'Qty':'9'*21}]:
    cli(dict(money,tolerances=rules),False)
cli(dict(money,compare_columns=['Amount']),False)
call['arguments']=dict(request=json.dumps(money))
assert run(['--local-tool','--run-prompt','table-review','-'],call['arguments'])['results'][0]['result']==result
raw=subprocess.check_output([binary,'--mcp','--allow','table_compare'],text=True,
                            input=''.join(json.dumps(dict(m,jsonrpc='2.0'))+'\n' for m in msgs),timeout=8)
assert json.loads(raw.splitlines()[-1])['result']['structuredContent']==result
print('容差邊界、大額數字、欄位篩選、工作範本和 MCP 通過')
