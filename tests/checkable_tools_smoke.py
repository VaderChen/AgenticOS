"""核對工具目錄的數值預檢篩選、分頁與權限。"""
import json
import subprocess
import sys

def run(*args, data=''):
    return subprocess.check_output([sys.argv[1], *args], input=data, text=True, timeout=20)

def find(query, limit=32):
    names = []
    while True:
        page = json.loads(run('--find-tools', query, '--json', '--limit', str(limit),
                              '--offset', str(len(names))))
        names.extend(r['tool']['name'] for r in page['matches'])
        assert len(set(names)) == len(names)
        if not page['more']:
            assert page['next_offset'] is None
            return names
        assert page['matches'] and page['next_offset'] == len(names)

names = find('is:checkable')
assert names == find('is:checkable', 7)
assert {'calculate', 'calculate_integer', 'convert_all_units', 'estimate_transfer', 'data_codec',
        'data_checksums', 'json_rank_grouped', 'json_pointer_page', 'json_apply'} <= set(names)
assert {'percentage_calc', 'compare_versions', 'cron_preview', 'json_compare_records'} <= set(names)
assert not find('system:is:checkable')
assert not find('is:checkable name:uuid_generate')
assert not find('is:core is:checkable')
assert find('is:CHECKABLE app:development.version-compare') == ['compare_versions']
query = 'is:checkable name:compare_*'
assert json.loads(run('--local-tool', 'desktop.list_tools', json.dumps(
    {'query':query, 'offset':'0'})))['mcp_names'] == find(query)
messages = [
    dict(id=1, method='initialize', params={'protocolVersion':'2025-11-25'}),
    dict(method='notifications/initialized'),
]
for offset in (0,1):
    messages.append(dict(id=2+offset, method='tools/call', params={
        'name':'agenticos.search', 'arguments':{'query':'is:checkable','offset':offset}}))
lines = ''.join(json.dumps(dict(jsonrpc='2.0', **msg))+'\n' for msg in messages)
out = run('--mcp','--defer-tools','--page-size','1','--allow',
          'compare_versions,percentage_calc,uuid_generate,compare_lists',
          '--deny','compare_lists',data=lines)
pages = [json.loads(row)['result']['structuredContent'] for row in out.splitlines()[1:]]
assert [p['next_offset'] for p in pages] == [1,None]
assert [t['name'] for p in pages for t in p['tools']] == ['compare_versions','percentage_calc']
print(len(names),'項工具支援數值預檢，CLI、應用篩選、MCP 權限與分頁通過')
