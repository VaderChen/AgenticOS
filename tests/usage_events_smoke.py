"""用相同的合成事件驗證 CLI、一般與按需 MCP，可另接隔離的 Codex App Server。"""
from pathlib import Path
import sys
import json
import gzip
import subprocess


def dumps(v):
    return json.dumps(v, ensure_ascii=False, separators=(",", ":"))


def fixture():
    def notice(thread, total):
        return dict(method="thread/tokenUsage/updated", params=dict(
            threadId=thread, tokenUsage=dict(
                last=dict(inputTokens=9, outputTokens=2, cachedInputTokens=5, reasoningOutputTokens=1),
                total=dict(inputTokens=total, outputTokens=8), modelContextWindow=16)))

    item = dict(type="event_msg", payload=dict(type="token_count", info=dict(
        total_token_usage=dict(input_tokens=900,output_tokens=200),
        last_token_usage=dict(input_tokens=12,output_tokens=4,reasoning_output_tokens=2), model_context_window=24)))
    local = dict(object="chat.completion.chunk", model="小型", context_size=48, choices=[],
                 usage=dict(prompt_tokens=40, completion_tokens=5, prompt_tokens_details=dict(cached_tokens=4)))
    return "\r\n".join([
        '\ufeff: start', 'event: message', '', 'id: 12', 'retry: 1500',
        'data: {"usage":null,"choices":[{"delta":{"content":"secret"}}]}',
        'data: '+dumps(local), 'data: [DONE]',
        dumps(notice('a',100)),dumps(notice('b',100)),dumps(notice('a',100)),dumps(notice('a',109)),
        dumps(dict(type='session_meta',payload={'id':'demo'})),
        dumps(dict(type='turn_context',payload={'model':'文字'})),dumps(item),dumps(item),
        dumps(dict(type='response.created',response={'usage':{'input_tokens':2000,'output_tokens':5}})),
        dumps(dict(type='response.completed',response={'model':'文字','usage':{'input_tokens':6,'output_tokens':3}},
                   preflight_tokens=8,context_size=32)),
        dumps(dict(type='turn.completed',usage={'input_tokens':9000,'output_tokens':99})),
        dumps(dict(type='event_msg',payload={'type':'token_count','info':None}))
    ])


def check(binary, codex=False):
    def run(*args, data='', success=True):
        result = subprocess.run([binary,*args],input=data,text=True,capture_output=True,timeout=30)
        assert (result.returncode==0)==success, (args,result.stderr[:512])
        assert 'secret' not in result.stdout + result.stderr
        if success:
            return json.loads(result.stdout)
        assert not result.stdout
        return result.stderr
    def check_mcp(args,report):
        for defer in (False,True):
            params=dict(name='usage_report',arguments=args)
            command=['--mcp','--allow','usage_report']
            if defer:
                params=dict(name='agenticos.call',arguments=params)
                command.append('--defer-tools')
            req=[dict(id=1,method='initialize',params=dict(protocolVersion='2025-06-18',capabilities={},clientInfo=dict(name='test',version='1'))),
                 dict(method='notifications/initialized'),dict(id=2,method='tools/call',params=params)]
            output=subprocess.check_output([binary,*command],text=True,input=''.join(dumps(dict(jsonrpc='2.0',**r))+'\n' for r in req),timeout=20)
            result=json.loads(output.splitlines()[-1])['result']
            assert not result.get('isError') and result['structuredContent']==report
    events=fixture()
    options=dict(group_by='model',rates=[dict(input='2',cached='1',output='5')],budget='0.05',
                 context_window='auto',reserve_output=9)
    args=dict(request=dumps(dict(events=events,**options)))
    report=run('--usage-report','--events',dumps(options),data=events)
    assert report['stream']==dict(events=14,skipped=6,duplicates=2),report
    assert report['records']==6 and report['input_tokens']==85 and report['output_tokens']==18
    assert report['cached_tokens']==19 and report['reasoning_tokens']==5
    assert report['context']['exceeded_count']==4 and report['context']['minimum_remaining']==-2
    assert report['cost']['unknown_cache_count']==2 and report['cost']['status']=='within'
    assert report['preflight']['delta']==-2 and 'comparison_rows' not in report
    assert [row['model'] for row in report['items']]==['小型',None,'文字']
    assert report==run('--local-tool','usage_report',data=dumps(args))
    assert report==run('--usage-report',data=args['request'])
    compressed=gzip.compress(events.encode())
    for blob in (compressed,gzip.compress(b': comment\n')+compressed):
        assert json.loads(subprocess.check_output(
            [binary,'--usage-report','--events',dumps(options)],input=blob,timeout=20))==report
    invalid=subprocess.run([binary,'--usage-report','--events'],input=compressed[:-3],capture_output=True,timeout=20)
    assert invalid.returncode and not invalid.stdout
    check_mcp(args, report)
    # 同一回合的中途用量及最後用量都出現，兩回合數字相同也須分開計。
    turns = events + '\n' + '\n'.join([
        '{"type":"turn.failed","error":{"message":"secret"}}',
        '{"type":"turn.completed","preflight_tokens":123,"usage":{"input_tokens":9000,"output_tokens":99,"cached_input_tokens":64,"reasoning_output_tokens":17}}',
        'data: {"object":"chat.completion.chunk","choices":[{}],"usage":{"prompt_tokens":40,"completion_tokens":3}}',
        'data: {"object":"chat.completion.chunk","usage":{"prompt_tokens":40,"completion_tokens":4}}',
        'data: {"object":"chat.completion.chunk","choices":[  ],"model":"小型","context_size":48,"usage":{"prompt_tokens":10,"completion_tokens":1}}',
        'data: [DONE]'])
    for mode, expected, cached in [('codex_exec', 18198, 64), ('chat_trailer', 56, 4)]:
        opts = dict(event_format=mode, group_by='model', rates=options['rates'], budget='0.05')
        if mode == 'chat_trailer':
            opts['context_window'] = 'auto'
        request = dict(request=dumps(dict(events=turns, **opts)))
        selected = run('--usage-report', '--events', dumps(opts), data=turns)
        assert selected['records'] == 2 and selected['total_tokens'] == expected, selected
        assert selected['stream']['event_format'] == mode and selected['stream']['skipped'] == 17
        assert selected['cached_tokens'] == cached and selected['cost']['priced'] == 2
        if mode == 'codex_exec':
            assert 'preflight' not in selected and selected['stream']['failed_turns'] == 1
            assert selected['reasoning_tokens'] == 17
        else:
            assert selected['context']['minimum_remaining'] == 3 and selected['items'][0]['model'] == '小型'
        assert selected == run('--usage-report', data=request['request'])
        assert selected == run('--local-tool', 'usage_report', data=dumps(request))
        assert selected == json.loads(subprocess.check_output(
            [binary, '--usage-report', '--events', dumps(opts)], input=gzip.compress(turns.encode()), timeout=20))
        check_mcp(request, selected)
        if codex:
            from mcp_codex_interop_smoke import invoke
            assert invoke(binary, ['--mcp','--allow','usage_report'], 'usage_report',
                          request, restrict=True)['structuredContent'] == selected
    run('--usage-report', '--events', '{"event_format":"codex_exec","context_window":"auto"}', data=turns, success=False)
    run('--usage-report', '--events', '{"event_format":"unknown"}', data=turns, success=False)
    run('--usage-report', data='{"records":[{"input_tokens":1,"output_tokens":2}],"event_format":"mixed"}', success=False)
    run('--usage-report', '--events', '{"event_format":"chat_trailer"}',
        data='data: {"object":"chat.completion.chunk","choices":[{}],"usage":{"input_tokens":10,"output_tokens":1}}',success=False)
    bulky = [{"content":"secret","args":[1,2,3]}]*25000
    raw = dict(input_tokens=12,output_tokens=4,input_tokens_details=dict(cached_tokens=7),
               output_tokens_details=dict(reasoning_tokens=2),content=bulky)
    projected = run('--usage-report','--events',data=dumps(raw)+'\n'+dumps(dict(usage=raw)))
    assert (projected['total_tokens'], projected['cached_tokens'], projected['reasoning_tokens'])==(32,14,4)
    print('Codex 回合、失敗事件、LocalAI 結尾、混合來源隔離與附帶大量本文的日誌通過')
    assert run('--usage-report','--events',data=events+'\n{"secret":',success=False).find('第 21 行')>=0
    run('--usage-report','--events',data='{"type":"event_msg","payload":{}}',success=False)
    run('--usage-report','--events',data='data: {"usage":{"input_tokens":10}}',success=False)
    run('--usage-report','--events',data=events+'\n[]',success=False)
    run('--usage-report','--events',data=' '*((8<<20)+1),success=False)
    run('--usage-report',data=dumps({'events':events,'records':[]}),success=False)
    run('--usage-report','--events',dumps({'records':[]}),success=False)
    line=dumps(dict(input_tokens=12,output_tokens=4,preflight_tokens=13,context_size=16,model="測試"))+'\n'
    big=run('--usage-report','--events',dumps(options),data=line*9000)
    assert big['total_tokens']==144000 and big['context']['exceeded_count']==9000
    assert big['preflight']['overestimated']==9000 and big['cost']['unknown_cache_count']==9000
    assert len(dumps(big))<2500 and 'comparison_rows' not in big
    if codex:
        from mcp_codex_interop_smoke import invoke
        reply=invoke(binary,['--mcp','--allow','usage_report'],'usage_report',args,restrict=True)
        assert reply['structuredContent']==report
        print('本機 Codex App Server 已直接驗證用量工具。')
    print('JSONL、SSE、分組、預算、重複快照、限制、CLI 與兩種 MCP 通過')


if __name__=='__main__':
    check(Path(sys.argv[1]).resolve(), '--codex' in sys.argv[2:])
