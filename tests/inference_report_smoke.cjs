'use strict';
const assert=require('node:assert/strict');
const {execFileSync}=require('node:child_process');
const {chromium,webkit}=require('playwright');
const bin=process.argv[2]||'target/debug/agenticos';
function run(args,input=''){
 return execFileSync(bin,args,{encoding:'utf8',maxBuffer:32*1024*1024,input}).trim();
}
const id='development.inference-report',tool='inference_report';
const pkg=JSON.parse(JSON.parse(run(['--bundled-apps-json'])).find(a=>a.id===id).package);
const serve=r=>r.fulfill(r.request().url().endsWith('/app.js')?
 {body:pkg.view.script,contentType:'text/javascript; charset=utf-8'}:
 {body:pkg.view.html,contentType:'text/html; charset=utf-8'});
for(const query of ['推論效能報表','推論基準比較','app:'+id]){
 assert.equal(JSON.parse(run(['--find-tools',query,'--limit','1','--json'])).matches[0].tool.name,tool);
}
(async()=>{
 for(const engine of [chromium,webkit]){
  const browser=await engine.launch(engine===webkit?{executablePath:process.env.WEBKIT_BIN}:{});
  try{
   const page=await browser.newPage({locale:'zh-TW',viewport:{width:880,height:650}});
   page.setDefaultTimeout(4000);
   const errors=[];page.on('pageerror',e=>errors.push(e.message));
   await page.route('**/*',serve);
   await page.goto('https://inference.test/');
   await page.evaluate(()=>Object.defineProperty(navigator,'clipboard',{value:{writeText:s=>window.tsv=s}}));
   await page.click('#demo');
   const request=await page.inputValue('#data');
   const result=JSON.parse(run(['--inference-report'],request));
   assert.deepEqual(JSON.parse(run(['--local-tool',tool],JSON.stringify({request}))),result);
   const msgs=[{id:1,method:'initialize',params:{protocolVersion:'2025-11-25',capabilities:{},clientInfo:{name:'smoke',version:'1'}}},{method:'notifications/initialized'},{id:2,method:'tools/call',params:{name:tool,arguments:{request}}}];
   const reply=run(['--mcp'],msgs.map(m=>JSON.stringify({jsonrpc:'2.0',...m})).join('\n')+'\n');
   assert.deepEqual(JSON.parse(reply.split('\n').at(-1)).result.structuredContent,result);
   assert.equal(await page.textContent('#first'),result.first_text_ms.p50+' ms');
   assert.equal(await page.textContent('#firstTail'),'P95 · '+result.first_text_ms.p95+' ms');
   assert.equal(await page.textContent('#speed'),result.generation_tokens_per_second.toFixed(1)+' token/s');
   if(process.argv[3])await page.screenshot({path:process.argv[3]+'/'+engine.name()+'.png'});
   await page.click('#copy');
   assert.equal((await page.evaluate(()=>window.tsv)).split('\n').length,5);
   await page.click('#pin');
   assert.equal(await page.getAttribute('#pin','aria-pressed'),'true');
   await page.click('#demo');
   const comparison=JSON.parse(await page.inputValue('#data'));
   comparison.baseline=JSON.parse(request);
   const pair=JSON.stringify(comparison);
   const expected=JSON.parse(run(['--inference-report'],pair));
   const c=expected.comparison;
   assert.equal(c.workload_verified,true);
   assert.equal(c.first_text_ms.p50.delta,-39);
   assert.equal(c.elapsed_ms.p95.delta,-430);
   assert.equal(await page.textContent('#wall'),expected.end_to_end_tokens_per_second.toFixed(1)+' token/s');
   assert.deepEqual(await page.locator('.change b').allTextContents(),['-25.8%','-13.5%','+15.5%','+17.7%']);
   assert.equal(await page.locator('.change [data-trend=better]').count(),4);
   assert.equal(await page.locator('th[scope=row]').count(),4);
   assert(await page.evaluate(()=>document.body.scrollHeight<=innerHeight));
   if(process.argv[3])await page.screenshot({path:process.argv[3]+'/'+engine.name()+'-pair.png'});
   await page.click('#json');
   assert.deepEqual(JSON.parse(await page.evaluate(()=>window.tsv)),comparison);
   await page.click('#copy');
   const table=(await page.evaluate(()=>window.tsv)).split('\n').map(line=>line.split('\t'));
   assert.equal(table.length,7);
   assert.deepEqual(table[1].slice(0,4),['first_text_ms_p50','151','112','-39']);
   assert.equal(Number(table[4][4]),c.end_to_end_tokens_per_second.change_pct);
   await page.fill('#data',pair);
   assert(await page.isDisabled('#json'));
   await page.click('#pin');
   assert.equal(await page.getAttribute('#pin','aria-pressed'),'false');
   assert.equal(await page.textContent('#first'),'112 ms');
   assert(!expected.checks);
   await page.click('#limits summary');
   const limits={max_first_text_p95_ms:278,max_elapsed_p95_ms:1690,min_generation_tps:40,min_end_to_end_tps:35,min_runs:4};
   for(const [k,v] of Object.entries(limits))await page.fill('#'+k,String(v));
   assert.equal(await page.textContent('#verdict'),'達標');
   assert(await page.evaluate(()=>getComputedStyle(document.querySelector('.change b')).color===getComputedStyle(document.querySelector('#fields b')).color));
   await page.fill('#min_runs','4.5');
   assert(await page.isDisabled('#json'));
   await page.fill('#min_runs','5');
   assert.equal(await page.textContent('#verdict'),'未達標');
   await page.click('#json');
   const exported=await page.evaluate(()=>window.tsv);
   assert.deepEqual(JSON.parse(exported).limits,{...limits,min_runs:5});
   assert.equal(JSON.parse(run(['--inference-report'],exported)).checks.passed,false);
   if(process.argv[3])await page.screenshot({fullPage:true,path:process.argv[3]+'/'+engine.name()+'-limits.png'});
   await page.fill('#data',JSON.stringify({...comparison,limits:{unknown:0}}));
   assert(await page.isDisabled('#json'));
   await page.fill('#data',JSON.stringify({...comparison,limits}));
   assert.equal(await page.textContent('#verdict'),'達標');
   assert(await page.isEditable('#min_runs')===false);
   const relative={max_first_text_p95_rise_pct:0,max_elapsed_p95_rise_pct:0,max_generation_drop_pct:0,max_end_to_end_drop_pct:0};
   await page.fill('#data',JSON.stringify({...comparison,limits:relative}));
   assert.equal(await page.locator('#fields [data-trend=better]').count(),4);
   await page.fill('#data',JSON.stringify({...comparison.baseline,baseline:{},limits:relative}));
   assert(await page.isDisabled('#json'));
   await page.fill('#data',JSON.stringify({...comparison.baseline,limits:relative}));
   assert.equal(await page.locator('#fields [data-trend=worse]').count(),4);
   await page.fill('#data',JSON.stringify({...comparison.baseline,baseline:{samples:comparison.samples,workload:comparison.workload,max_output_tokens:comparison.max_output_tokens},limits:relative}));
   assert.equal(await page.locator('#fields [data-trend=worse]').count(),4);
   await page.click('#json');
   const slower=await page.evaluate(()=>window.tsv);
   const checks=JSON.parse(run(['--inference-report'],slower)).checks;
   assert.equal(checks.passed,false);
   for(const [key,metric] of Object.entries(checks.metrics)){
    assert.equal(await page.textContent('#'+key+' + b'),'未達標 · '+metric.actual.toFixed(2)+'%');
   }
   const withPrivate=structuredClone(comparison);
   withPrivate.samples[0].prompt='private';
   withPrivate.baseline.pid=37;
   await page.fill('#data',JSON.stringify(withPrivate));
   await page.click('#json');
   assert.deepEqual(JSON.parse(await page.evaluate(()=>window.tsv)),comparison);
   for(const [name,v] of [['workload','other'],['max_output_tokens',32],['samples',[]]]){
    const invalid=structuredClone(comparison);
    invalid.baseline[name]=v;
    await page.fill('#data',JSON.stringify(invalid));
    assert(await page.isDisabled('#copy'));
    assert(await page.isDisabled('#json'));
    assert.equal(await page.getAttribute('#data','aria-invalid'),'true');
   }
   const missing=structuredClone(comparison);
   delete missing.workload;delete missing.baseline.workload;
   missing.baseline.samples.forEach(row=>{row.elapsed_ms=row.first_text_ms=0;row.backend='cpu'});
   await page.fill('#data',JSON.stringify(missing));
   assert.match(await page.textContent('#status'),/負載/);
   assert.equal(await page.locator('.change b').first().textContent(),'—');
   await page.fill('#data',pair);
   await page.setViewportSize({width:350,height:550});
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
   const data=JSON.parse(request);
   data.samples[1].backend='cpu';
   await page.fill('#data',JSON.stringify(data));
   assert(await page.isDisabled('#copy'));
   assert.equal(await page.locator('#rows tr').count(),0);
   await page.click('#reset');
   assert(await page.isDisabled('#pin'));
   assert.equal(await page.locator('#rows tr').count(),0);
   const large={samples:Array(128).fill(comparison.samples[0]),baseline:{samples:Array(128).fill(comparison.baseline.samples[0])}};
   await page.fill('#data',JSON.stringify(large));
   assert.equal(await page.locator('#rows tr').count(),128);
   await page.evaluate(()=>Object.defineProperty(window,'webkit',{value:{messageHandlers:{documentEditor:{}}}}));
   await page.click('#json');
   assert.match(await page.textContent('#status'),/16 KiB/);
   await page.click('#copy');
   assert.equal((await page.evaluate(()=>window.tsv)).split('\n').length,7);
   large.samples.push(large.samples[0]);
   await page.fill('#data',JSON.stringify(large));
   assert(await page.isDisabled('#copy'));
   for(const [locale,expectedTitle] of [['en-US','Copy comparison'],['ja-JP','比較表をコピー'],['ko-KR','비교표 복사']]){
    const localized=await browser.newPage({locale,viewport:{width:360,height:620}});
    localized.on('pageerror',e=>errors.push(e.message));
    await localized.route('**/*',serve);
    await localized.goto('https://inference.test/');
    await localized.fill('#data',JSON.stringify({...comparison,limits}));
    assert.equal(await localized.locator('#fields [data-trend=better]').count(),5);
    assert.equal(await localized.textContent('#copy'),expectedTitle);
    assert(await localized.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
    assert.equal(await localized.locator('.change [data-trend=better]').count(),4);
    await localized.close();
   }
   assert.deepEqual(errors,[]);
   console.log(engine.name(),'推論基準比較、四語窄視窗、CLI、MCP、128 筆上限及剪貼簿驗證通過');
  }finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
