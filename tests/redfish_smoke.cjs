// 以臨時 CA 與僅綁回送介面的管理端點驗證完整 CLI。測試結束即清除憑證。
const assert = require('node:assert/strict');
const fs = require('node:fs');
const https = require('node:https');
const os = require('node:os');
const path = require('node:path');
const {execFileSync,spawn} = require('node:child_process');
const binary = path.resolve(process.argv[2] || 'target/release/agenticos-monitor');
const dir = fs.mkdtempSync(path.join(os.tmpdir(),'agenticos-redfish-'));
function openssl(...args) {
  execFileSync('openssl',args,{cwd:dir,stdio:'pipe'});
}
function command(args,input='') {
  return new Promise((resolve,reject)=>{
    const child=spawn(binary,args,{env:{...process.env,XDG_CONFIG_HOME:dir},stdio:[input?'pipe':'ignore','pipe','pipe']});
    let out='',error='';
    child.stdout.on('data',b=>out+=b);
    child.stderr.on('data',b=>error+=b);
    child.on('error',reject);
    child.on('close',code=>resolve({code,out,error}));
    if(child.stdin) {
      child.stdin.on('error',err=>{if(err.code!=='EPIPE') reject(err);});
      child.stdin.end(input);
    }
  });
}
const root='/redfish/v1/';
const ref=leaf=>({'@odata.id':root+leaf});
const collection=(...members)=>({Members:members});
const entries={
  '':{RedfishVersion:'1.20.0',Systems:ref('Systems'),Chassis:ref('Chassis'),Managers:ref('Managers'),UpdateService:ref('UpdateService')},
  Managers:collection({...ref('Managers/1'),Name:'BMC'}),
  'Managers/1':{Name:'BMC',FirmwareVersion:'3.26',ManagerType:'BMC',EthernetInterfaces:ref('Managers/1/EthernetInterfaces')},
  'Managers/1/EthernetInterfaces':collection({...ref('Managers/1/EthernetInterfaces/1'),MACAddress:'02:00:00:00:00:01'}),
  Systems:collection(ref('Systems/1')),
  'Systems/1':{Name:'Rack 1',Model:'QA system',Status:{Health:'OK'},PowerState:'On',ProcessorSummary:{Count:2},MemorySummary:{TotalSystemMemoryGiB:64},
    Boot:{BootSourceOverrideEnabled:'Once',BootSourceOverrideTarget:'Pxe'},Processors:ref('Systems/1/Processors'),LogServices:ref('Systems/1/LogServices'),
    Actions:{'#ComputerSystem.Reset':{target:root+'Systems/1/Actions/ComputerSystem.Reset','@Redfish.ActionInfo':root+'Systems/1/ResetActionInfo'}}},
  'Systems/1/ResetActionInfo':{Parameters:[{Name:'ResetType',AllowableValues:['On','GracefulRestart']}]},
  'Systems/1/Processors':collection({...ref('Systems/1/Processors/1'),Model:'QA processor'}),
  'Systems/1/LogServices':collection({...ref('Systems/1/LogServices/SEL'),Entries:ref('Systems/1/LogServices/SEL/Entries')}),
  'Systems/1/LogServices/SEL/Entries':{...collection({Id:'1',Message:'First event'}),'Members@odata.nextLink':'?page=2'},
  'Systems/1/LogServices/SEL/Entries?page=2':collection({Id:'2',Message:'Second event',OEM:{Identity:'private-field'}}),
  UpdateService:{FirmwareInventory:ref('UpdateService/FirmwareInventory')},
  'UpdateService/FirmwareInventory':collection({...ref('UpdateService/FirmwareInventory/BIOS'),Version:'2.2'}),
  'TaskService/TaskMonitors/1':{TaskState:'Running'},
  Chassis:collection(ref('Chassis/1'),ref('Chassis/2')),
  'Chassis/1':{Name:'Front',Model:'Rackmount',Sensors:ref('Sensors'),EnvironmentMetrics:ref('Env'),
    ThermalSubsystem:ref('Cooling'),PowerSubsystem:ref('Supply')},
  Sensors:{...collection({...ref('Sensors/1'),Name:'Inlet'}),'Members@odata.nextLink':'?page=2'},
  'Sensors?page=2':collection(ref('Sensors/2'),ref('Sensors/1'),ref('Sensors/hidden'),ref('Sensors/removed'),
    {...ref('Sensors/empty'),Name:'Spare',Reading:null,ReadingUnits:'V',Status:{State:'Absent'}}),
  'Sensors/1':{Name:'Inlet',Reading:31.5,ReadingUnits:'Cel',Status:{Health:'Warning'},
    Thresholds:{UpperCaution:{Reading:30},LowerCaution:{Reading:0},UpperCritical:{Reading:45}}},
  'Sensors/2':{Name:'Fan',Reading:1700,ReadingUnits:'RPM'},
  'Chassis/2':{Name:'Rear',Thermal:ref('Thermal'),Power:ref('Power')},
  Env:{TemperatureCelsius:{Reading:31.5,DataSourceUri:root+'Sensors/1'},HumidityPercent:{Reading:48}},
  Cooling:{Fans:ref('Fans'),ThermalMetrics:ref('Temps')},
  Fans:collection({Name:'Fan A',SpeedPercent:{Reading:42,SpeedRPM:1890}}),
  Temps:{TemperatureReadingsCelsius:[{DeviceName:'DIMM 1',Reading:40}]},
  Supply:{PowerSupplies:ref('PowerSupplies')},
  PowerSupplies:collection({Name:'PSU A',Metrics:ref('PSUmetrics')}),
  PSUmetrics:{InputPowerWatts:{Reading:65},OutputPowerWatts:{Reading:59}},
  Thermal:{Temperatures:[{Name:'Board',ReadingCelsius:32,UpperThresholdFatal:92}]},
  Power:{PowerControl:[{Name:'PSU',PowerConsumedWatts:82}],Voltages:[{Name:'Rail',ReadingVolts:12.075}]}
};
(async()=>{
  let server;
  try {
    openssl('req','-x509','-newkey','rsa:2048','-nodes','-subj','/CN=AgenticOS QA CA','-days','1','-keyout','ca.key','-out','ca.pem');
    openssl('req','-newkey','rsa:2048','-nodes','-subj','/CN=localhost','-keyout','tls.key','-out','tls.csr');
    fs.writeFileSync(path.join(dir,'extensions'),'basicConstraints=critical,CA:FALSE\nsubjectAltName=DNS:localhost,IP:127.0.0.1\nextendedKeyUsage=serverAuth\n');
    openssl('x509','-req','-in','tls.csr','-CA','ca.pem','-CAkey','ca.key','-CAcreateserial','-days','1','-extfile','extensions','-out','tls.pem');
    let mode='',authenticated=0,unexpected=0,actions=0;
    let nextPage;
    const requests=[];
    server=https.createServer({key:fs.readFileSync(path.join(dir,'tls.key')),cert:fs.readFileSync(path.join(dir,'tls.pem'))},(req,res)=>{
      if(req.headers.authorization!=='Basic '+Buffer.from('reader:fixture-pass').toString('base64')){res.writeHead(401);res.end();return;}
      authenticated++;
      const key=req.url.slice(root.length);
      if(req.method==='POST' && key==='Systems/1/Actions/ComputerSystem.Reset'){
        actions++;
        let body='';
        req.on('data',chunk=>body+=chunk);
        req.on('end',()=>{
          assert.deepEqual(JSON.parse(body),{ResetType:'GracefulRestart'});
          res.writeHead(202,{Location:root+'TaskService/TaskMonitors/1'});
          res.end();
        });
        return;
      }
      if(mode==='waitForFirst' && key==='Sensors?page=2'){
        nextPage.then(()=>{res.setHeader('Content-Type','application/json');res.end(JSON.stringify(entries[key]));});
        return;
      }
      requests.push(key);
      if(mode==='bmcPartial' && key==='Systems/1/LogServices/SEL/Entries?page=2'){
        res.writeHead(503);res.end();return;
      }
      if(mode==='offline' && key===''){res.writeHead(503);res.end();return;}
      if(key==='Sensors/hidden'||key==='Sensors/removed'){
        res.writeHead(mode==='unauthorized'?401:key.endsWith('hidden')?403:404);res.end();return;
      }
      let item=entries[key];
      if(mode==='large' && key==='Sensors') item=collection(...Array.from({length:175},(_,i)=>ref('bulk/'+i)));
      if(mode==='large' && key.startsWith('bulk/')) item={Name:key,Reading:1,ReadingUnits:'W'};
      if(req.method!=='GET'||!req.url.startsWith(root)||!item) {
        unexpected++;res.writeHead(404);res.end();return;
      }
      res.setHeader('content-type','application/json');
      if(mode==='foreign' && key==='Sensors?page=2') res.end(JSON.stringify(collection({'@odata.id':'https://localhost:1/redfish/v1/secret'})));
      else if(mode==='cycle' && key==='Sensors?page=2') res.end(JSON.stringify({...item,'Members@odata.nextLink':'?page=2'}));
      else res.end(JSON.stringify(item));
    });
    await new Promise((res,rej)=>{server.once('error',rej);server.listen(0,'127.0.0.1',res);});
    const origin='https://127.0.0.1:'+server.address().port;
    const add=(name,url,extra=[])=>command(['add','redfish',name,url,'reader',...extra],'fixture-pass\n');
    assert.notEqual((await add('insecure',origin.replace('https:','http:'))).code,0);
    assert.equal((await add('unknown-ca',origin)).code,0);
    assert.notEqual((await command(['read','unknown-ca','--json'])).code,0);
    assert.equal(authenticated,0);
    const form=await command(['add','--form','--ca',path.join(dir,'ca.pem')],['redfish','lab',origin,'reader','fixture-pass',''].join('\n'));
    assert.equal(form.code,0,form.error);
    const config=path.join(dir,'agenticos','controllers','lab.json');
    assert.equal(fs.statSync(config).mode&0o777,0o600);
    const r=await command(['read','lab','--json']);assert.equal(r.code,0,r.error);
    const rows=JSON.parse(r.out);
    for(const [key,value] of [['Inlet','31.5'],['Fan','1700.0'],['Board','32.0'],['PSU','82.0'],['Rack 1 · RAM','64.0']]){
      assert.equal(rows.find(row=>row.label===key)?.value,value,key);
    }
    assert.equal(rows.filter(r=>r.label==='Inlet').length,1);
    assert.equal(requests.filter(k=>k==='Sensors/1').length,1);
    const inlet=rows.find(r=>r.label==='Inlet');
    assert.equal(inlet.health,'warning');assert.equal(inlet.available,true);
    assert.deepEqual(inlet.thresholds,{lower_warning:0,upper_warning:30,upper_critical:45});
    assert.equal(rows.find(r=>r.label==='Board').thresholds.upper_fatal,92);
    assert.equal(rows.find(r=>r.label==='Spare').available,false);
    assert.deepEqual(rows.filter(r=>r.key==='notice').map(r=>r.value),['HTTP 403','HTTP 404']);
    for(const [name,value,unit] of [['Fan A','42.0','%'],['Fan A','1890.0','RPM'],['DIMM 1','40.0','°C'],
      ['PSU A · Input','65.0','W'],['PSU A · Output','59.0','W'],['HumidityPercent','48.0','%'],['Rail','12.075','V']])
      assert.ok(rows.some(r=>r.label===name&&r.value===value&&r.unit===unit),name);
    requests.length=0;
    const inv=await command(['inventory','lab','--json']);assert.equal(inv.code,0,inv.error);
    assert.ok(JSON.parse(inv.out).some(r=>r.label==='BMC · Firmware'&&r.value==='3.26'));
    assert.ok(!requests.includes('Sensors'));
    const ui=await command(['read','--ui-v2','lab']);assert.equal(ui.code,0,ui.error);
    const fields=ui.out.split('\n').find(s=>s.startsWith('M\tsensor\tInlet\t')).split('\t');
    assert.deepEqual(fields.slice(5),['warning','','','0','30','45','']);
    assert.equal(unexpected,0);
    console.log('Redfish HTTPS 讀取通過，含設備、分頁感測器與舊版電源及散熱資源，共 '+rows.length+' 筆。');
    const bmc=async (...args)=>{
      const result=await command(['bmc','lab',...args,'--json']);
      assert.equal(result.code,0,result.error);
      return JSON.parse(result.out);
    };
    const power=await bmc('power');
    assert.equal(power.entries[0].data.PowerState,'On');
    assert.equal(power.entries[0].uri,root+'Systems/1');
    assert.equal((await bmc('boot')).entries[0].data.Boot.BootSourceOverrideTarget,'Pxe');
    assert.ok((await bmc('hardware')).entries.some(e=>e.kind==='processor' && e.data.Model==='QA processor'));
    assert.ok((await bmc('network')).entries.some(e=>e.kind==='ethernet-interface'));
    assert.ok((await bmc('firmware')).entries.some(e=>e.kind==='firmware' && e.data.Version==='2.2'));
    for(const [selection,value] of [['power','On'],['boot','Pxe'],['events','First event'],
      ['hardware','QA processor'],['firmware','2.2'],['network','02:00:00:00:00:01']]){
      const desktop=await command(['bmc','lab',selection,'--ui-events']);
      assert.equal(desktop.code,0,desktop.error);
      assert.ok(desktop.out.startsWith('S\tlocal\n') && desktop.out.endsWith('END\n'));
      assert.match(desktop.out,/^BEGIN\tbmc$/m);
      assert.ok(desktop.out.split('\n').some(line=>line.includes('\tbmc_record\t')&&line.split('\t')[4]===value),selection);
    }
    mode='bmcPartial';
    const partial=await command(['bmc','lab','events','--ui-events']);
    assert.equal(partial.code,0,partial.error);
    assert.match(partial.out,/First event/);
    assert.match(partial.out,/\tbmc_partial\t/);
    assert.ok(partial.out.endsWith('END\n'));
    mode='';
    const event=entries['Systems/1/LogServices/SEL/Entries'].Members[0];
    const original=event.Message;
    event.Message='會議\n已結束'.repeat(24);
    const long=await command(['bmc','lab','events','--ui-events']);
    assert.equal(long.code,0,long.error);
    const parts=long.out.split('\n').map(line=>line.split('\t')).filter(row=>row[2]==='bmc_record' && row[4].includes('會議'));
    assert.ok(parts.length>1 && parts.every(row=>Buffer.byteLength(row[4])<=119));
    assert.equal(parts.map(row=>row[4]).join(''),event.Message.replaceAll('\n',' '));
    event.Message=original;
    const stream=await command(['bmc','lab','events','--json-lines']);
    assert.equal(stream.code,0,stream.error);
    assert.deepEqual(stream.out.trim().split('\n').map(JSON.parse).filter(e=>e.kind==='event').map(e=>e.data.Message),
      ['First event','Second event']);
    const bad=await command(['bmc','lab','power','off',root+'Systems/1']);
    assert.notEqual(bad.code,0);assert.match(bad.error,/ForceOff/);
    assert.equal(actions,0);
    assert.notEqual((await command(['bmc','lab','power','restart'])).code,0);
    assert.notEqual((await command(['bmc','lab','resource','https://localhost:1/redfish/v1/secret'])).code,0);
    const receipt=await bmc('power','restart',root+'Systems/1');
    assert.equal(receipt.receipt,'accepted');assert.equal(actions,1);
    assert.equal((await bmc('resource',receipt.task_uri)).TaskState,'Running');
    console.log('Redfish 管理 API 通過事件分頁、資源讀取、開機設定、韌體與電源動作回執測試。');
    const available=await command(['bmc','agent-list','0']);
    assert.equal(available.code,0,available.error);
    assert.deepEqual(JSON.parse(available.out).controllers.map(entry=>entry.controller),['lab','unknown-ca']);
    assert.ok(!available.out.includes(origin) && !available.out.includes('fixture-pass'));
    const events=entries['Systems/1/LogServices/SEL/Entries?page=2'].Members;
    events[0].Message='Second event reader fixture-pass '+origin+' '+Buffer.from('reader:fixture-pass').toString('base64');
    const denied=await command(['bmc','agent-read','lab','reset','0']);
    assert.notEqual(denied.code,0);
    const view=await command(['bmc','agent-read','lab','events','0']);
    assert.equal(view.code,0,view.error);
    assert.equal(JSON.parse(view.out).status,'ok');
    assert.ok(JSON.parse(view.out).entries.some(entry=>entry.data.Message?.startsWith('Second event')));
    for(const secret of ['reader','fixture-pass','127.0.0.1','private-field',Buffer.from('reader:fixture-pass').toString('base64')])
      assert.ok(!view.out.includes(secret),secret);
    assert.equal(actions,1);
    events[0].Message='Second event';
    console.log('Agent 查詢只回傳控制器別名與讀值，已排除密碼、認證資料、來源位址和廠商私有欄位。');
    mode='offline';
    const watch=spawn(binary,['watch','lab','--ui-v2'],{env:{...process.env,XDG_CONFIG_HOME:dir},stdio:['ignore','pipe','ignore']});
    try {
      await new Promise((resolve,reject)=>{
        let pending='',failed=false,sampled=false;
        const timer=setTimeout(()=>reject(Error('持續取樣未在連線恢復後更新')),26000);
        watch.once('error',reject);
        watch.once('close',()=>{clearTimeout(timer);reject(Error('持續取樣提前結束'));});
        watch.stdout.on('data',chunk=>{
          pending+=chunk.toString();
          const lines=pending.split('\n');pending=lines.pop();
          for(const line of lines){
            if(line.startsWith('ERR\t') && line.includes('503')){failed=true;mode='';}
            if(failed && line.startsWith('M\tsensor\tInlet\t31.5\t')) sampled=true;
            if(sampled && line==='END'){clearTimeout(timer);resolve();}
          }
        });
      });
    } finally {watch.kill();}
    console.log('同一個持續取樣程序在控制器恢復後，自動取得下一筆讀值。');
    mode='waitForFirst';
    let release;
    nextPage=new Promise(resolve=>{release=resolve;});
    const live=spawn(binary,['read','lab','--ui-events'],{env:{...process.env,XDG_CONFIG_HOME:dir},stdio:['ignore','pipe','pipe']});
    let output='',first=false;
    const timeout=setTimeout(()=>{release();live.kill();},6000);
    try {
      live.stdout.on('data',chunk=>{
        output+=chunk;
        if(!first && /R\t\d+\tsensor\tInlet\t31.5\t/.test(output)){first=true;release();}
      });
      const code=await new Promise((resolve,reject)=>{live.once('close',resolve);live.once('error',reject);});
      assert.equal(code,0);assert.ok(first);assert.match(output,/R\t\d+\tsensor\tFan\t/);assert.ok(output.endsWith('END\n'));
    } finally {clearTimeout(timeout);release();live.kill();}
    console.log('Redfish 已在第二頁回覆前交付第一筆感測值。');
    mode='foreign';
    const reject=await command(['read','lab','--json']);
    assert.notEqual(reject.code,0);assert.match(reject.error,/離開已登錄/);
    mode='cycle'; const cycle=await command(['read','lab']);assert.notEqual(cycle.code,0);assert.match(cycle.error,/循環/);
    mode='unauthorized'; const auth=await command(['read','lab']);assert.notEqual(auth.code,0);assert.match(auth.error,/401/);
    mode='large'; requests.length=0;
    const bulk=await command(['read','lab','--json']);assert.equal(bulk.code,0,bulk.error);
    const bounded=JSON.parse(bulk.out);
    assert.ok(bounded.filter(r=>r.key==='sensor').length>100);
    assert.equal(bounded.filter(r=>r.key==='notice').length,1);
    assert.equal(requests.length,160);
    const firstPage=JSON.parse((await command(['bmc','agent-read','lab','sensors','0'])).out);
    const secondPage=JSON.parse((await command(['bmc','agent-read','lab','sensors',String(firstPage.next_offset)])).out);
    assert.equal(firstPage.entries.length,24);
    assert.equal(firstPage.next_offset,24);
    assert.notDeepEqual(firstPage.entries,secondPage.entries);
    assert.equal(firstPage.notice_count,1);
    assert.equal((await command(['remove','lab'])).code,0);assert.ok(!fs.existsSync(config));
    console.log('已驗證新舊散熱與電源、門檻與缺值、韌體資訊、同源分頁、部分資源拒絕、循環分頁與登入失敗。');
  } finally {
    if(server)await new Promise(resolve=>server.close(resolve));
    fs.rmSync(dir,{recursive:true,force:true});
  }
})().catch(e=>{console.error(e);process.exitCode=1;});
