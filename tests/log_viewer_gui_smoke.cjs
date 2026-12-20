'use strict';
const {chromium,webkit}=require('playwright-core'),assert=require('node:assert/strict');
const exec=require('node:child_process').execFileSync,bin=process.argv[2];
const catalog=JSON.parse(exec(bin,['--bundled-apps-json'],{maxBuffer:32<<20}));
const view=JSON.parse(catalog.find(a=>a.id==='development.log-viewer').package).view;
(async()=>{
 for(const engine of [chromium,webkit]){
  const browser=await engine.launch(engine===webkit?{executablePath:process.env.GAMES_WEBKIT_BIN}:{});
  try{
   for(const locale of ['zh-TW','en','ja','ko']){
    const p=await browser.newPage({locale,viewport:{width:960,height:680}});
    const errors=[];p.on('pageerror',e=>errors.push(e.message));
    p.setDefaultTimeout(5000);
    await p.route('**/*',r=>r.fulfill(r.request().url().endsWith('/app.js')?
      {body:view.script,contentType:'text/javascript; charset=utf-8'}:{body:view.html,contentType:'text/html; charset=utf-8'}));
    await p.goto('https://log.test/');
    assert(await p.isHidden('#open'));
    assert.equal(await p.locator('#rows tr').count(),7);
    await p.click('#levels .error');await p.selectOption('#context','1');
    assert.equal(await p.locator('#rows tr.context').count(),2);
    if(process.argv[3]&&locale==='zh-TW')await p.screenshot({path:process.argv[3]+'/'+engine.name()+'.png',fullPage:true});
    const text=Array.from({length:45},(_,i)=>i%2?'error Timeout '+i:'{"severity":"notice","msg":"<b>正文</b>"}').join('\n');
    await p.fill('#text',text);await p.fill('#query','timeOUT');
    await p.click('#next');
    assert.equal(await p.locator('mark').count(),2);
    assert.equal(await p.locator('#rows td:last-child b').count(),0);
    await p.evaluate(()=>Object.defineProperty(navigator,'clipboard',{value:{writeText:async s=>window.saved=s}}));
    await p.click('#copy');
    const actual=await p.evaluate(()=>JSON.parse(window.saved));
    const data={text,level:'error',query:'timeOUT',context:1,offset:20};
    assert.deepEqual(actual,JSON.parse(exec(bin,['--log-query','-'],{input:JSON.stringify(data)})));
    await p.check('#newest');
    await p.fill('#exclude','TIMEOUT 43');
    for(const offset of [0,20]){
     if(offset)await p.click('#next');
     await p.click('#copy');
     const spec={...data,offset,exclude:'TIMEOUT 43',newest:true};
     const result=JSON.parse(exec(bin,['--log-query','-'],{input:JSON.stringify(spec)}));
     assert.deepEqual(await p.evaluate(()=>JSON.parse(window.saved)),result);
     assert.equal(result.matched,21);
    }
    await p.click('#clear');
    await p.click('#clear');
    const prefix=n=>String(n).padStart(2,'0');
    const daily=Array.from({length:24},(_,hour)=>Array.from({length:1+(hour*7)%13},(_,i)=>
      prefix(hour)+':'+prefix(i)+' INFO worker ready')).flat();
    const mixed=['Dec 18 23:00:03 box daemon.err task[1]: sync','[00:15] WARN retry',
       '2026-12-19T00:59:59.123+08:00 ERROR timeout','2026-12-19 01:00 INFO ready',
       '{"timestamp":"23:32:02Z","level":"error","x/y":[{"at":"00:21"}],"ms":12}',
       '{"ts":"07:10","level":"warn","x/y":[{"at":"01:00"}],"ms":99}',
       '{"time":"bad","timestamp":100,"ts":"12:10"}','11:60 ERROR bad','[11:30 INFO bad',
       '    at 13:01',...daily,...Array.from({length:10},()=> '23:56:11 WARN retry')].join('\n');
    await p.fill('#text',mixed);
    await p.click('#hours-toggle');
    const checkHours=async(hours,extra={})=>{
     await p.click('#copy');
     const expected=JSON.parse(exec(bin,['--log-query','-'],{input:JSON.stringify({text:mixed,hours,...extra})}));
     assert.deepEqual(await p.evaluate(()=>JSON.parse(window.saved)),expected);
     return expected;
    };
    const allHours=await checkHours({});
    assert.equal(allHours.hours.bins.length,24);
    assert.equal(allHours.hours.skipped,4);
    assert.equal(await p.locator('#hours-chart button').count(),24);
    const lastHour=p.locator('#hours-chart button').last();
    await p.evaluate(()=>{
     window.firstBar=document.querySelector('#hours-chart span');
     const parse=JSON.parse;window.parsedLines=0;
     JSON.parse=(text,...args)=>{
      if(typeof text==='string'&&text.startsWith('{"timestamp":'))window.parsedLines++;
      return parse(text,...args);
     };
    });
    await lastHour.click();
    assert.equal(await lastHour.getAttribute('aria-pressed'),'true');
    assert(await p.evaluate(()=>firstBar===document.querySelector('#hours-chart span')&&parsedLines===0));
    const focused=await checkHours({from:'23:00',until:'24:00'});
    assert.equal(focused.matched,allHours.hours.bins[23].count);
    await lastHour.click();await checkHours({});
    await p.check('#zone-enable');
    const utc=await checkHours({utc_offset:'Z'});
    assert.equal(utc.hours.bins[16].count,1);
    assert.equal(utc.hours.bins[23].count,1);
    assert.equal(utc.hours.skipped,utc.total-2);
    await p.fill('#zone-target','+0545');
    await p.fill('#zone-assume','-03:30');
    await checkHours({utc_offset:'+05:45',assume_offset:'-03:30'});
    assert.equal(await p.evaluate(()=>parsedLines),0);
    for(const width of [960,320]){
     await p.setViewportSize({width,height:810});
     assert(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
     if(process.argv[3]&&locale==='zh-TW')await p.screenshot({path:process.argv[3]+'/'+engine.name()+'-zone-'+width+'.png',fullPage:true});
    }
    await p.fill('#zone-target','America/New_York');
    await checkHours({time_zone:'America/New_York',assume_offset:'-03:30'});
    assert.equal(await p.evaluate(()=>parsedLines),0);
    const dst=['2026-03-08T06:59:59Z WARN before','2026-03-08T07:00:00Z INFO after',
      '[2026-11-01T01:30-0400] ERROR retry','{"timestamp":"2026-11-01T06:30:00Z","level":"error"}',
      '2026-07-01 05:30 WARN summer','05:30Z INFO missing date','2026-02-29T06:30Z ERROR bad date',
      '2026-01-01T05:30Z INFO winter'].join('\n');
    await p.fill('#text',dst);
    await p.fill('#zone-assume','Z');
    await p.fill('#hours-from','01:00');
    await p.fill('#hours-until','02:00');
    await p.click('#copy');
    const selected=await p.evaluate(()=>JSON.parse(window.saved));
    const region={time_zone:'America/New_York',assume_offset:'Z',from:'01:00',until:'02:00'};
    assert.deepEqual(selected,JSON.parse(exec(bin,['--log-query','-'],{input:JSON.stringify({text:dst,hours:region})})));
    assert.equal(selected.matched,4);
    for(const width of [960,320]){
     await p.setViewportSize({width,height:790});
     assert(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
     if(process.argv[3]&&locale==='zh-TW')await p.screenshot({path:process.argv[3]+'/'+engine.name()+'-regional-'+width+'.png',fullPage:true});
    }
    const epochText=['{"timestamp":"1772953199999999999","level":"warn"}',
     '{"timestamp":"1772953200000000000","level":"error"}','{"timestamp":"-1","level":"info"}',
     '{"timestamp":3600000,"level":"info"}','{"timestamp":3600.25,"level":"debug"}',
     '{"timestamp":0,"level":"info"}','{"timestamp":1772953199999999999,"level":"error"}',
     '[3600] WARN test','2026-03-08T07:00Z INFO sync','{"event":{"at":"-0.01"}}'].join('\n');
    await p.fill('#text',epochText);
    await p.click('#hours-clear');
    const epochCheck=async opts=>{
     await p.click('#copy');
     const expected=JSON.parse(exec(bin,['--log-query','-'],{input:JSON.stringify({text:epochText,hours:opts})}));
     assert.deepEqual(await p.evaluate(()=>JSON.parse(window.saved)),expected);
    };
    assert(await p.locator('#unix-unit').evaluate(el=>el.labels[0].innerText.length>0));
    for(const unit of ['s','ms','us','ns']){
     await p.selectOption('#unix-unit',unit);
     await epochCheck({time_zone:'America/New_York',assume_offset:'Z',unix_unit:unit});
    }
    await p.evaluate(()=>window.parsedLines=0);
    await p.fill('#zone-target','Asia/Taipei');
    await epochCheck({time_zone:'Asia/Taipei',assume_offset:'Z',unix_unit:'ns'});
    assert.equal(await p.evaluate(()=>parsedLines),0);
    for(const width of [320,960]){
     await p.setViewportSize({width,height:820});
     assert(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
     if(process.argv[3]&&locale==='zh-TW')await p.screenshot({path:process.argv[3]+'/'+engine.name()+'-unix-'+width+'.png',fullPage:true});
    }
    await p.fill('#time-path','/event/at');await p.selectOption('#unix-unit','s');
    await epochCheck({pointer:'/event/at',time_zone:'Asia/Taipei',assume_offset:'Z',unix_unit:'s'});
    await p.fill('#time-path','');await p.selectOption('#unix-unit','');
    await epochCheck({time_zone:'Asia/Taipei',assume_offset:'Z'});
    await p.fill('#zone-target','Fake/Unknown');
    await p.waitForSelector('#hours-plot',{state:'hidden'});
    assert(await p.isDisabled('#copy'));
    await p.fill('#text',mixed);
    await p.click('#hours-clear');
    await p.fill('#zone-target','+24:00');
    await p.waitForSelector('#hours-plot',{state:'hidden'});
    assert(await p.isDisabled('#copy'));
    await p.uncheck('#zone-enable');
    await checkHours({});
    await p.setViewportSize({width:960,height:680});
    await p.fill('#hours-from','23:30');await p.fill('#hours-until','01:00');
    await p.selectOption('#context','1');
    const range={from:'23:30',until:'01:00'};
    await checkHours(range,{context:1});
    assert.equal(await p.locator('#hours-chart [aria-pressed=true]').count(),2);
    if(process.argv[3]&&locale==='zh-TW'){
     await p.mouse.move(0,0);
     await p.screenshot({path:process.argv[3]+'/'+engine.name()+'-hours.png',fullPage:true});
    }
    await p.fill('#time-path','/x~1y/0/at');
    await p.click('#field-toggle');await p.fill('#stats','/ms');
    const custom=await checkHours({...range,pointer:'/x~1y/0/at'},{context:1,stats:'/ms'});
    assert.equal(custom.stats.count,1);assert.equal(custom.stats.max,12);
    await p.setViewportSize({width:360,height:650});
    assert(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
    assert(await p.locator('#time-label').evaluate(e=>e.clientHeight<parseFloat(getComputedStyle(e).lineHeight)*1.5));
    await p.locator('#rows tr').first().scrollIntoViewIfNeeded();
    if(process.argv[3]&&locale==='zh-TW')await p.screenshot({path:process.argv[3]+'/'+engine.name()+'-hours-small.png',fullPage:true});
    await p.fill('#hours-until','23:30');
    await p.waitForSelector('#hours-plot',{state:'hidden'});assert(await p.isDisabled('#copy'));
    await p.click('#hours-clear');await checkHours({pointer:'/x~1y/0/at'},{context:1,stats:'/ms'});
    await p.fill('#time-path','/~2');
    await p.waitForSelector('#hours-plot',{state:'hidden'});assert(await p.isDisabled('#copy'));
    await p.click('#hours-toggle');await checkHours(undefined,{context:1,stats:'/ms'});
    await p.click('#clear');
    assert(await p.isHidden('#hours-panel'));assert.equal(await p.inputValue('#time-path'),'');
    await p.setViewportSize({width:960,height:680});
    const records=['INFO 500', '{"level":"error","http":{"status":500},"a/b":[{"~id":"Sync"}]}',
       '{"level":"info","http":{"status":"500"}}','{"level":"debug","http":{"status":null}}',
       '{"level":"warn"}','{bad','[]','{"level":"error","http":{"status":500.0}}'].join('\n');
    await p.fill('#text',records);await p.click('#field-toggle');
    await p.fill('#stats','/http/status');
    await p.waitForSelector('#stats-result b');
    assert.deepEqual(await p.locator('#stats-result b').allTextContents(),['2','6','500','500','500','500']);
    await p.click('#copy');
    assert.deepEqual(await p.evaluate(()=>JSON.parse(window.saved)),JSON.parse(exec(bin,['--log-query','-'],
      {input:JSON.stringify({text:records,stats:'/http/status'})})));
    await p.fill('#group','/http/status');
    await p.waitForSelector('#groups code');
    await p.click('#summary-copy');
    assert.deepEqual(await p.evaluate(()=>JSON.parse(window.saved)),JSON.parse(exec(bin,['--log-query','-'],
      {input:JSON.stringify({text:records,stats:'/http/status',group_by:'/http/status',summary_only:true})})));
    if(locale==='zh-TW') await p.screenshot({path:process.argv[3]+'/groups-'+engine.name()+'.png'});
    await p.fill('#group','');
    await p.fill('#stats','/absent');
    await p.waitForFunction(()=>document.querySelector('#stats-result b')?.textContent==='0');
    assert.equal(await p.locator('#stats-result b').last().textContent(),'—');
    await p.fill('#stats','broken');
    await p.waitForSelector('#stats-result',{state:'hidden'});
    assert(await p.isDisabled('#copy'));
    await p.fill('#stats','');
    for(const [mode,value,pointer='/http/status'] of [
      ['number',500],['gt',500],['gte',500],['lt',501],['lte',499],['between',[500,599]],['equals','500'],['exists'],['missing'],['contains','YN','/a~1b/0/~0id'],
      ['exists',undefined,'/constructor'],['exists',undefined,'/a~1b/length']]){
     await p.fill('#field-path',pointer);
     await p.selectOption('#field-mode',mode);
     if(mode==='between'){
      await p.fill('#field-value',String(value[0]));
      await p.fill('#field-upper',String(value[1]));
     }else if(value!==undefined)await p.fill('#field-value',String(value));
     await p.click('#copy');
     const expected=JSON.parse(exec(bin,['--log-query','-'],{input:JSON.stringify({text:records,field:{pointer,mode,value}})}));
     assert.deepEqual(await p.evaluate(()=>JSON.parse(window.saved)),expected);
     if(process.argv[3]&&locale==='zh-TW'&&mode==='number')await p.screenshot({path:process.argv[3]+'/'+engine.name()+'-field.png',fullPage:true});
    }
    await p.fill('#field-path','/http/status');
    await p.selectOption('#field-mode','between');
    await p.fill('#field-value','500');await p.fill('#field-upper','599');
    await p.waitForFunction(()=>document.querySelectorAll('#rows tr').length===2);
    if(process.argv[3]&&locale==='zh-TW')await p.screenshot({path:process.argv[3]+'/'+engine.name()+'-range.png',fullPage:true});
    await p.setViewportSize({width:360,height:650});
    assert(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
    await p.click('#field-add');
    const second='.field-rule:nth-child(2) ';
    await p.fill(second+'input:first-child','/a~1b/0/~0id');
    await p.selectOption(second+'select','contains');
    await p.fill(second+'input:nth-child(3)','yn');
    const field=[{pointer:'/http/status',mode:'between',value:[500,599]},
                 {pointer:'/a~1b/0/~0id',mode:'contains',value:'yn'}];
    for(const field_mode of ['all','any']){
     await p.selectOption('#field-join',field_mode);
     await p.click('#copy');
     const expected=JSON.parse(exec(bin,['--log-query','-'],{input:JSON.stringify({text:records,field,field_mode})}));
     assert.deepEqual(await p.evaluate(()=>JSON.parse(window.saved)),expected);
     assert(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
    }
    await p.fill('#stats','/http/status');
    await p.waitForSelector('#stats-result b');
    assert(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
    await p.click('#field-toggle');
    assert(await p.isHidden('#stats-result'));
    assert.equal(await p.locator('#rows tr').count(),8);
    await p.click('#field-toggle');await p.selectOption('#field-join','all');
    assert.equal(await p.locator('#rows tr').count(),1);
    if(process.argv[3]&&locale==='zh-TW'){
     await p.setViewportSize({width:1024,height:740});
     await p.screenshot({path:process.argv[3]+'/'+engine.name()+'-rules.png',fullPage:true});
     await p.setViewportSize({width:360,height:650});
    }
    if(locale==='zh-TW'){
     // 同一路徑的第二個條件只改變比對值，翻頁與切換組合不重新解析日誌。
     await p.fill(second+'input:first-child','/http/status');
     await p.selectOption(second+'select','number');
     await p.fill(second+'input:nth-child(3)','500');
     await p.waitForFunction(()=>document.querySelectorAll('#rows tr').length===2);
     await p.evaluate(()=>{
      window.parses=0;
      const parse=JSON.parse;
      JSON.parse=(text,...rest)=>{
       if(typeof text==='string'&&text.startsWith('{'))window.parses++;
       return parse(text,...rest);
      };
     });
     await p.fill(second+'input:nth-child(3)','501');
     await p.waitForFunction(()=>!document.querySelectorAll('#rows tr').length);
     await p.selectOption('#field-join','any');
     assert.equal(await p.locator('#rows tr').count(),2);
     assert.equal(await p.evaluate(()=>window.parses),0);
    }
    await p.click(second+'button');
    assert(await p.isHidden('#field-join'));
    assert.equal(await p.locator('#rows tr').count(),2);
    await p.fill('#field-upper','499');
    await p.waitForFunction(()=>document.getElementById('message').textContent.length>0);
    assert(await p.isDisabled('#copy'));
    await p.fill('#field-upper','500');
    await p.waitForFunction(()=>document.querySelectorAll('#rows tr').length===2);
    await p.fill('#field-path','/~2');
    await p.waitForFunction(()=>document.getElementById('message').textContent.length>0);
    assert(await p.isDisabled('#copy'));
    if(locale==='zh-TW'){
     for(let i=1;i<8;i++)await p.click('#field-add');
     assert(await p.isDisabled('#field-add'));
     assert.equal(await p.locator('.field-rule').count(),8);
    }
    await p.click('#field-reset');
    assert.equal(await p.locator('.field-rule').count(),1);
    assert(!await p.isDisabled('#field-add'));
    assert(await p.isHidden('#field-upper'));
    assert.equal(await p.inputValue('#field-upper'),'');
    assert.equal(await p.locator('#rows tr').count(),8);
    await p.click('#field-toggle');await p.selectOption('#field-mode','equals');
    await p.setViewportSize({width:360,height:650});
    assert(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
    await p.click('#clear');assert.equal(await p.locator('#rows tr').count(),0);
    assert(!await p.isChecked('#newest'));assert.equal(await p.inputValue('#exclude'),'');
    await p.locator('#text').evaluate(el=>{el.value='x\n'.repeat(4097);el.dispatchEvent(new Event('input'))});
    await p.waitForFunction(()=>document.getElementById('message').textContent.includes('4096'));
    assert(await p.isDisabled('#copy'));
    if(locale==='zh-TW'){
     await p.setViewportSize({width:960,height:680});
     await p.addInitScript(()=>{
      window.webkit={messageHandlers:{documentEditor:{postMessage:async cmd=>{
       if(cmd.startsWith('clip\n')){window.saved=JSON.parse(cmd.slice(5));return 'OK'}
       if(cmd==='log-system')return 'E\tio';
       return JSON.stringify({exit_code:0,source:'/tmp/服務.log',scan_limited:true,
        stdout:'Dec 18 11:20:00 box daemon.info app[3]: start\nDec 18 11:21:00 box daemon.err app[3]: timeout\n'+
         (cmd==='log-refresh'?'Dec 18 11:21:02 box daemon.err app[3]: retry\n':'')});
      }}}};
     });
     await p.reload();await p.click('#open');await p.click('#levels .error');
     assert.equal(await p.locator('#rows tr').count(),1);
     await p.check('#follow');
     await p.waitForFunction(()=>document.querySelectorAll('#rows tr').length===2,null,{timeout:9000});
     const input=await p.inputValue('#text');
     await p.click('#copy');
     assert.deepEqual(await p.evaluate(()=>window.saved),JSON.parse(exec(bin,['--log-query','-'],{input:JSON.stringify({text:input,level:'error'})})));
     if(process.argv[3])await p.screenshot({path:process.argv[3]+'/'+engine.name()+'-live.png'});
     await p.click('#system');
     assert.equal(await p.inputValue('#text'),input);assert(!await p.isChecked('#follow'));
     assert.match(await p.textContent('#message'),/權限/);
     await p.setViewportSize({width:360,height:650});
     assert(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
     await p.fill('#text','INFO edited');assert(await p.isHidden('#live'));
    }
    assert.deepEqual(errors,[]);await p.close();
    console.log(engine.name(),locale,'時段圖、搜尋、前後文、分頁、複製及窄視窗通過');
   }
  }finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
