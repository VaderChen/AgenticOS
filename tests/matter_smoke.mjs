// 僅在獨立 IPv6 網段的暫存 Alpine 容器執行，service.mjs、node_modules 放在同一目錄。
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { chownSync, mkdirSync, statSync, writeFileSync, existsSync } from 'node:fs';
import { once } from 'node:events';
import { setTimeout as sleep } from 'node:timers/promises';
import { ServerNode, Endpoint, Logger, LogLevel } from '@matter/main';
import { OnOffLightDevice } from '@matter/main/devices/on-off-light';
assert.equal(process.env.AGENTICOS_MATTER_SMOKE, '1');
const run = '/run/agenticos-matter', home = '/var/lib/agenticos-matter';
for (const path of [run, home]) {
    mkdirSync(path, {mode: path===run ? 0o750 : 0o700});
    chownSync(path,1001,1000);
}
async function cli(args, input='', expect=true, uid=1000) {
    const proc = spawn('agenticos',args,{uid,gid:uid,timeout:80000,stdio:[input?'pipe':'ignore','pipe','pipe']});
    const result = { stdout:'', stderr:'' };
    proc.stdout.on('data', part=>result.stdout+=part);
    proc.stderr.on('data', part=>result.stderr+=part);
    proc.stdin?.end(input);
    [result.status] = await once(proc,'close');
    if (!expect) { assert.notEqual(result.status,0); return; }
    assert.equal(result.status,0,result.stderr);
    return result.stdout.trim();
}
const matter = async (...args)=>JSON.parse(await cli(['--matter',...args]));
const check = async predicate => {
    for(let i=0;i<100;++i) { if(await predicate()) return; await sleep(150); }
    throw Error('等待 Matter 狀態逾時');
};
let service;
async function start(){
    service=spawn(process.execPath,['service.mjs'],{uid:1001,gid:1000,env:{...process.env,HOME:home},stdio:'inherit'});
    await check(async()=>(await matter('status')).running);
    assert.equal(statSync(run+'/control.sock').mode & 0o777,0o660);
    await cli(['--matter','list'],'',false,1002);
}
async function stop(){
    const done=once(service,'exit');
    service.kill('SIGTERM');
    await done;
    service=null;
}
async function mcp(name, args, allow=name) {
    const commands = [
        {id:1,method:'initialize',params:{protocolVersion:'2025-11-25'}},
        {method:'notifications/initialized'},
        {id:2,method:'tools/list',params:{}},
        {id:3,method:'tools/call',params:{name,arguments:args}}
    ];
    const input=commands.map(v=>JSON.stringify({jsonrpc:'2.0',...v})).join('\n')+'\n';
    const out=(await cli(['--mcp','--allow',allow],input)).split('\n').map(s=>JSON.parse(s));
    const schema=out.find(r=>r.id===2).result.tools.find(t=>t.name===name);
    const reply=out.find(r=>r.id===3);
    if(allow!==name) {assert.ok(!schema && (reply.error || reply.result?.isError));return;}
    assert.equal(schema.annotations.readOnlyHint,name!=='matter_set_power');
    assert.equal(reply.result?.isError,false,JSON.stringify(reply));
    return reply.result.structuredContent;
}
Logger.defaultLogLevel=LogLevel.FATAL;
const lamp=await ServerNode.create({id:'testlight',network:{port:5571}});
const led=await lamp.add(new Endpoint(OnOffLightDevice,{id:'light'}));
try {
    assert.equal((await matter('status')).running,false);
    await lamp.start();
    await start();
    const ui = async body => JSON.parse(await cli(['--matter-ui'],JSON.stringify(body)));
    assert.deepEqual((await ui({action:'list'})).devices,[]);
    assert.equal((await ui({action:'unpair',id:'*'})).error,'invalid_request');
    if (process.env.AGENTICOS_MATTER_MAC === '1') {
        const changes=[];
        led.events.onOff.onOff$Changed.on(value=>changes.push(value));
        writeFileSync('/tmp/fixture', lamp.state.commissioning.pairingCodes.manualPairingCode, {mode:0o600});
        while(!existsSync('/tmp/verified'))await sleep(200);
        assert.deepEqual(changes,[true,false]);
        assert.equal((await matter('status')).paired,0);
        console.log('Mac App 已經由隔離控制器完成配對、開燈、關燈與移除');
    } else {
        assert.equal((await mcp('matter_status',{})).paired,0);
        assert.equal((await mcp('matter_discover',{})).candidates.length,1);
        console.log('非特權帳號、socket 權限與 IPv6 網路探索通過');
        await cli(['--matter','pair'],'wrong\n',false);
        const {id}=JSON.parse(await cli(['--matter','pair'],lamp.state.commissioning.pairingCodes.manualPairingCode+'\n'));
        const device=async()=>(await matter('list')).devices.find(d=>d.id===id);
        const state=async value=>{
            const d=await device();
            return d?.online && d.endpoints[0]?.on===value && led.state.onOff.onOff===value;
        };
        await check(()=>state(false));
        const info = (await ui({action:'list'})).devices[0];
        assert.ok(info.online && info.endpoints[0].light);
        const endpoint=String((await device()).endpoints[0].endpoint);
        await cli(['--matter','on',id,'99'],'',false);
        await cli(['--matter','toggle',id,endpoint],'',false);
        const cmd={id,endpoint,power:'on'};
        await mcp('matter_set_power',cmd,'matter_devices');
        assert.equal(led.state.onOff.onOff,false);
        assert.ok((await mcp('matter_set_power',cmd)).accepted);
        await check(()=>state(true));
        console.log('配對、權限拒絕、無效端點拒絕、MCP 開燈及訂閱狀態通過');
        await stop();
        await start();
        await check(()=>state(true));
        assert.equal((await mcp('matter_devices',{})).devices[0].id,id);
        assert.ok((await matter('off',id,endpoint)).accepted);
        await check(()=>state(false));
        for (const on of [true,false]) {
            assert.ok((await ui({action:'power',on,id,endpoint:Number(endpoint)})).accepted);
            await check(()=>state(on));
        }
        assert.equal((await matter('unpair',id)).removed,id);
        assert.equal((await matter('status')).paired,0);
        console.log('重啟保留配對、CLI 關燈與解除配對通過');
    }
} finally {
    if (service?.exitCode===null) await stop();
    await lamp.close();
}
