'use strict';
const assert=require('node:assert/strict');
const {spawnSync}=require('node:child_process');
const {chromium,webkit}=require('playwright');
const bin=process.argv[2]||'target/debug/agenticos';
function run(args,input='',fail=false){
 const r=spawnSync(bin,args,{input,encoding:'utf8',maxBuffer:32*1024*1024});
 if(fail){assert.notEqual(r.status,0);return}
 assert.equal(r.status,0,r.stderr);return r.stdout.trim();
}
const apps=JSON.parse(run(['--bundled-apps-json']));
const cases=[
 ['development.usage-report','usage_report','模型用量報表'],
 ['utilities.disk-allocation','disk_allocation','磁碟空間估算'],
 ['office.print-plan','print_plan','列印用紙估算'],
 ['office.restock','restock','整箱補貨']
];
function check(tool,request){
 const raw=JSON.stringify(request);
 const direct=JSON.parse(run(['--'+tool.replaceAll('_','-')],raw));
 const args={request:raw};
 assert.deepEqual(JSON.parse(run(['--local-tool',tool],JSON.stringify(args))),direct);
 const messages=[
  {id:1,method:'initialize',params:{protocolVersion:'2025-11-25',capabilities:{},clientInfo:{name:'smoke',version:'1'}}},
  {method:'notifications/initialized'},
  {id:2,method:'tools/call',params:{name:tool,arguments:args}}
 ];
 const output=run(['--mcp'],messages.map(m=>JSON.stringify({jsonrpc:'2.0',...m})).join('\n')+'\n');
 assert.deepEqual(JSON.parse(output.split('\n').at(-1)).result.structuredContent,direct);
 if(tool==='usage_report'){
  messages[2].params={name:'agenticos.call',arguments:messages[2].params};
  const result=run(['--mcp','--allow',tool,'--defer-tools'],messages.map(m=>JSON.stringify({jsonrpc:'2.0',...m})).join('\n')+'\n');
  assert.deepEqual(JSON.parse(result.split('\n').at(-1)).result.structuredContent,direct);
 }
 return direct;
}
assert.equal(check('usage_report',{records:[{input_tokens:0,output_tokens:1}]}).cached_tokens,null);
assert.equal(check('disk_allocation',{rows:'0\t1\n4096\t2'}).slack_bytes,0);
assert.equal(check('restock',{rows:'1\t4\t5\t2'}).boxes,0);
assert.equal(check('print_plan',{rows:'5 3\n12 2',per_side:2,duplex:true}).sheets,12);
const partial={rows:'20 3 10-12, 1-4,3-4,7,7\n12\t2\t2-6',per_side:2,duplex:true};
assert.deepEqual(check('print_plan',{...partial,parity:'odd'}).items,[[12,6,3,9],[4,2,2,2]]);
assert.deepEqual(check('print_plan',{...partial,parity:'even'}).items,[[12,6,3,9],[6,4,2,4]]);
assert.deepEqual(check('print_plan',{rows:'1 2',parity:'even'}).items,[[0,0,0,0]]);
assert.equal(check('print_plan',{rows:'9007199254740991 1 1-9007199254740991',parity:'odd'}).pages,4503599627370496);
for(const range of ['0','2-1','11','1-','1,,2','-3','1-2-3','1 2','1\t2']){
 run(['--print-plan'],JSON.stringify({rows:'10 1 '+range}),true);
}
run(['--print-plan'],JSON.stringify({rows:'10 1',parity:'bad'}),true);
for(const [name,req] of [['print-plan',{rows:'1 0'}],['restock',{rows:'1\t2\t3\t0'}],['disk-allocation',{rows:'1\t2',block:513}],['disk-allocation',{rows:'9007199254740991\t9'}],['usage-report',{records:[{input_tokens:1}]}]])run(['--'+name],JSON.stringify(req),true);
(async()=>{
 for(const engine of [chromium,webkit]){
  const browser=await engine.launch(engine===webkit?{executablePath:process.env.WEBKIT_BIN}:{});
  try{for(const [id,name,q] of cases){
   const pkg=JSON.parse(apps.find(a=>a.id===id).package);
   for(const query of [q,'app:'+id]){
    assert.equal(JSON.parse(run(['--find-tools',query,'--limit','1','--json'])).matches[0].tool.name,name);
   }
   const page=await browser.newPage({locale:'zh-TW',viewport:{width:840,height:620}});
   page.setDefaultTimeout(4000);
   const errors=[];page.on('pageerror',e=>errors.push(e.message));
   await page.route('**/*',r=>r.fulfill(r.request().url().endsWith('/app.js')?{body:pkg.view.script,contentType:'text/javascript; charset=utf-8'}:{body:pkg.view.html,contentType:'text/html; charset=utf-8'}));
   await page.goto('https://reports.test/');
   await page.evaluate(()=>Object.defineProperty(navigator,'clipboard',{value:{writeText:s=>window.tsv=s}}));
   await page.click('#demo');
   const rows=await page.inputValue('#data');
   const usage=name==='usage_report';
   const result=check(name,usage?{records:rows.split('\n').map(s=>JSON.parse(s))}:name==='print_plan'?{rows,per_side:2,duplex:true}:{rows});
   await page.click('#copy');
   const tsv=(await page.evaluate(()=>window.tsv)).split('\n');
   if(usage){
    assert.equal(result.cache_hit_ratio,0.7);
    assert.equal(result.total_tokens,3140);
    assert.equal(result.reasoning_reports,2);
    assert.equal(result.reasoning_tokens,168);
    assert.equal(result.reasoning_base_tokens,420);
    assert.equal(result.reasoning_ratio,0.4);
    assert.equal(await page.textContent('#share'),'40.0%');
    assert.equal(await page.textContent('#reasonBase'),'168 / 420');
    assert.deepEqual(tsv.at(-1).split('\t').slice(1),['2600','1260','540','168','3140']);
    if(process.argv[3])await page.screenshot({path:process.argv[3]+'/'+engine.name()+'-usage.png',fullPage:true});
    const ranked=check(name,{records:rows.split('\n').map(s=>JSON.parse(s)),group_by:'model',limit:1});
    assert.equal(ranked.total_tokens,3140);
    assert.equal(ranked.groups,2);
    assert.equal(ranked.next_offset,1);
    assert.equal(ranked.items[0].cache_hit_ratio,0.8);
    assert.equal(ranked.items[0].reasoning_ratio,0.5);
    await page.check('#group');
    await page.click('#copy');
    const grouped=(await page.evaluate(()=>window.tsv)).split('\n');
    assert.equal(grouped[1],'agent-a\t2\t2000\t360\t80.0%\t50.0%\t2360');
    assert.equal(grouped.at(-1),'合計\t3\t2600\t540\t70.0%\t40.0%\t3140');
    if(process.argv[3])await page.screenshot({path:process.argv[3]+'/'+engine.name()+'-models.png',fullPage:true});
    const fingerprint=require('node:crypto').createHash('sha256').update(JSON.stringify(pkg.view)).digest('hex');
    assert(require('node:fs').readFileSync('apps/bundled-view-updates.tsv','utf8').includes(id+'\t257c38dcb1b75dfea1f713393ff230a074f9b31dd475907195facff1fe075245\t'+fingerprint));
    assert(await page.isHidden('#auditChoice'));
    await page.uncheck('#group');
    await page.click('#exampleAudit');
    const inputs=(await page.inputValue('#data')).split('\n').map(line=>JSON.parse(line));
    const audit=check(name,{records:inputs});
    assert.deepEqual(audit.preflight,{checked:3,estimated:781,actual:782,delta:1,underestimated:1,overestimated:1,max_absolute_delta:8});
    assert.deepEqual(audit.comparison_rows,[[0,248,248,0],[1,385,393,8],[2,148,141,-7]]);
    assert((await page.textContent('#audit')).includes('低估 1'));
    await page.click('#copy');
    const comparison=(await page.evaluate(()=>window.tsv)).split('\n');
    assert.deepEqual(comparison.slice(1,-1).map(row=>row.split('\t').map(Number)),audit.comparison_rows.map(([i,...values])=>[i+1,...values]));
    assert.equal(comparison.at(-1),'合計\t781\t782\t1');
    if(process.argv[3])await page.screenshot({path:process.argv[3]+'/'+engine.name()+'-preflight.png',fullPage:true});
    await page.locator('#compare').focus();
    await page.keyboard.press('Space');
    assert.equal(await page.locator('#rows tr').count(),4);
    assert(await page.isHidden('#audit'));
    await page.check('#compare');
    await page.check('#group');
    const estimates=check(name,{records:inputs,group_by:'model'});
    await page.click('#copy');
    const modelAudit=(await page.evaluate(()=>window.tsv)).split('\n');
    assert.equal(modelAudit[1],'local-b\t1\t385\t393\t8\t1\t0');
    assert.equal(agreements(estimates.items[0]),modelAudit[1]);
    function agreements(row) {
     const p=row.preflight;
     return [row.model,p.checked,p.estimated,p.actual,p.delta,p.underestimated,p.overestimated].join('\t');
    }
    await page.setViewportSize({width:350,height:630});
    assert(await page.isHidden('thead'));
    assert.equal(await page.locator('#rows td:nth-child(5)').first().getAttribute('data-label'),'差額');
    assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth&&document.querySelector('.scroll').scrollWidth<=document.querySelector('.scroll').clientWidth));
    if(process.argv[3])await page.screenshot({path:process.argv[3]+'/'+engine.name()+'-group-mobile.png',fullPage:true});
    await page.setViewportSize({width:840,height:620});
    for(const bad of [-1,1.5,4294967296,'3']){
     const item={input_tokens:3,output_tokens:1,preflight_tokens:bad};
     run(['--usage-report'],JSON.stringify({records:[item]}),true);
     await page.fill('#data',JSON.stringify(item));
     assert(await page.isDisabled('#copy'));
    }
    const mixed=[{response:{model:'=1+2',usage:{input_tokens:5,output_tokens:1}}},{input_tokens:2,output_tokens:1}];
    const report=check(name,{records:mixed,group_by:'model'});
    assert.deepEqual(report.items.map(i=>i.model),['=1+2',null]);
    await page.fill('#data',mixed.map(r=>JSON.stringify(r)).join('\n'));
    await page.click('#copy');
    assert((await page.evaluate(()=>window.tsv)).includes("\n'=1+2\t1\t5\t1\t\t\t6\n未標示"));
    await page.uncheck('#group');
    const records=[{params:{tokenUsage:{last:{inputTokens:1,outputTokens:0,reasoningOutputTokens:0},total:{inputTokens:5000,outputTokens:1000}}}},
     {usage:{prompt_tokens:1,completion_tokens:10,completion_tokens_details:{reasoning_tokens:11}}},
     {response:{usage:{input_tokens:20,output_tokens:5}}}];
    const event={type:'token_count',info:{last_token_usage:{input_tokens:15,output_tokens:3,cached_input_tokens:5,reasoning_output_tokens:2},
      total_token_usage:{input_tokens:200,output_tokens:100},model_context_window:30}};
    for(const row of [event,{type:'event_msg',payload:event}]){
     const one=check(name,{context_window:'auto',group_by:'model',records:[row]});
     assert.equal(one.items[0].context.minimum_remaining,12);
     await page.fill('#data',JSON.stringify(row));
     assert.equal(await page.textContent('#sum'),'18');
     assert.equal(await page.textContent('#share'),'66.7%');
    }
    await page.fill('#data',JSON.stringify({type:'token_count',info:{total_token_usage:event.info.total_token_usage}}));
    assert(await page.isDisabled('#copy'));
    const partial=check(name,{records});
    assert.equal(partial.reasoning_tokens,0);
    assert.equal(partial.reasoning_ratio,null);
    await page.fill('#data',records.map(r=>JSON.stringify(r)).join('\n'));
    assert.equal(await page.textContent('#share'),'—');
    assert.equal(await page.textContent('#sum'),String(partial.total_tokens));
    assert.deepEqual(await page.locator('#rows td:nth-child(5)').allTextContents(),['0','—','—']);
    await page.fill('#data',JSON.stringify({tokenUsage:{total:{inputTokens:2,outputTokens:4}}}));
    assert(await page.isDisabled('#copy'));
    await page.click('#demo');
    assert.equal(await page.textContent('#ratio'),'70.0%');
    assert.equal(tsv.at(-1).split('\t').at(-1),String(result.total_tokens));
    await page.click('#costTitle');
    const recordsForCost=rows.split('\n').map(s=>JSON.parse(s));
    const rates=[{input:'2',cached:'0.5',output:'8'}];
    const bill=async (budget,expected)=>{
     await page.fill('#budget',budget);
     await page.click('#apply');
     const calculated=check(name,{records:recordsForCost,rates,budget,group_by:'model'});
     assert.equal(calculated.cost.status,expected);
     assert.equal(await page.textContent('#lower'),calculated.cost.minimum);
     assert.equal(await page.textContent('#upper'),calculated.cost.maximum??'費率不全');
     assert.equal(await page.getAttribute('#decision','data-status'),expected);
     return calculated;
    };
    await page.fill('#billInput','2');
    await page.fill('#billCached','0.5');
    await page.click('#apply');
    assert(await page.locator('#billOutput').evaluate(el=>el===document.activeElement&&el.getAttribute('aria-invalid')==='true'));
    await page.fill('#billOutput','8');
    const priced=await bill('0.007','uncertain');
    assert.deepEqual(priced.cost.unknown_cache,[2]);
    assert.equal(priced.cost.minimum,'0.00643');
    assert.equal(priced.cost.maximum,'0.00763');
    await page.check('#group');
    await page.click('#copy');
    const costRows=(await page.evaluate(()=>window.tsv)).split('\n').slice(1).map(line=>line.split('\t').slice(-2));
    assert.deepEqual(costRows,[...priced.items,priced].map(x=>[x.cost.minimum,x.cost.maximum]));
    await bill('0.006','over');
    await bill('0.00763','within');
    if(process.argv[3])await page.screenshot({path:process.argv[3]+'/'+engine.name()+'-cost.png',fullPage:true});
    await page.click('#byModel');
    const local=page.locator('#overrides fieldset').filter({hasText:'local-b'}).locator('input');
    await local.nth(0).fill('0');
    assert(await page.isHidden('#costResult'));
    await local.nth(2).fill('0');
    rates.push({model:'local-b',input:'0',output:'0'});
    await bill('0.006','within');
    for(const id of ['billInput','billOutput','billCached'])await page.fill('#'+id,'');
    rates.shift();
    assert.deepEqual((await bill('1','uncertain')).cost.unpriced,[0,2]);
    await page.setViewportSize({width:320,height:560});
    assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
    await page.click('#clearRates');
    assert(await page.isHidden('#costResult'));
    await page.fill('#billInput','0.000001');
    await page.fill('#billOutput','0');
    await page.fill('#data','{"input_tokens":1,"output_tokens":0}');
    await page.click('#apply');
    assert.equal(await page.textContent('#lower'),'0.000000000001');
    await page.fill('#billInput','0.0000001');
    await page.click('#apply');
    assert(await page.isHidden('#costResult'));
    assert.equal(await page.getAttribute('#billInput','aria-invalid'),'true');
    await page.click('#reset');
    assert.equal(await page.inputValue('#billInput'),'');
    assert(await page.isDisabled('#copy'));
   }else{
    assert.deepEqual(tsv.slice(1,-1).map(s=>s.split('\t').slice(1).map(Number)),result.items);
    if(name==='disk_allocation'){
     await page.selectOption('#compare','512');
     const alt=check(name,{rows,compare_block:512}).comparison;
     assert.equal((await page.textContent('#delta')).replaceAll(',',''),String(alt.delta_bytes));
     await page.click('#copy');
     assert.equal((await page.evaluate(()=>window.tsv)).split('\n').at(-1),[512,alt.allocated_bytes,alt.slack_bytes,alt.delta_bytes].join('\t'));
     if(process.argv[3])await page.screenshot({path:process.argv[3]+'/'+engine.name()+'-disk.png',fullPage:true});
     await page.selectOption('#block','512');
     assert.equal((await page.textContent('#first')).replaceAll(',',''),String(check(name,{rows,block:512}).allocated_bytes));
    }
   }
   if(name==='print_plan'){
    await page.fill('#data',partial.rows);
    for(const parity of ['odd','even','all']){
     await page.selectOption('#parity',parity);
     const expected=check(name,{...partial,parity});
     await page.click('#copy');
     const copied=await page.evaluate(()=>window.tsv);
     assert.deepEqual(copied.split('\n').slice(1,-1).map(r=>r.split('\t').slice(1).map(Number)),expected.items);
    }
    await page.fill('#data','1 2');await page.selectOption('#parity','even');
    assert.equal(await page.textContent('#sheets'),'0');
    assert(!(await page.textContent('#ratio')).includes('NaN'));
    for(const row of ['5 2 3-1','5 1 6','5 2 1,,2']){
     await page.fill('#data',row);
     assert(await page.isDisabled('#copy'));
    }
    await page.click('#demo');
    if(process.argv[3])await page.screenshot({path:process.argv[3]+'/'+engine.name()+'.png',fullPage:true});
   }
   await page.setViewportSize({width:350,height:550});
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
   if(usage){
    await page.check('#group');
    await page.fill('#data',JSON.stringify({model:'x'.repeat(128),input_tokens:1,output_tokens:2}));
    assert(await page.evaluate(()=>document.querySelector('.scroll').scrollWidth<=document.querySelector('.scroll').clientWidth));
    await page.uncheck('#group');
    assert(await page.isHidden('thead'));
    assert.equal(await page.locator('.scroll').getAttribute('tabindex'),'0');
    assert.equal(await page.locator('#rows td:nth-child(5)').first().getAttribute('data-label'),'推理');
   }
   await page.fill('#data',rows+'\nbad');
   assert(await page.isDisabled('#copy'));
   assert.equal(await page.locator('#rows tr').count(),0);
   await page.click('#reset');
   assert.deepEqual(errors,[]);
   await page.close();
   console.log(engine.name(),id,'通過');
  }}finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
