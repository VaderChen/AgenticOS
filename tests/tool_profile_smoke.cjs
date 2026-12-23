'use strict';
// 以內建套件驗證本機輸出、貼上與快照，桌面和窄視窗都不能水平溢出。
const assert=require('node:assert/strict');
const {spawnSync}=require('node:child_process');
const {chromium,webkit}=require('playwright');
const bin=process.argv[2]||'target/debug/agenticos';
function run(args,data) {
  const p=spawnSync(bin,args,{encoding:'utf8',input:data,maxBuffer:32*1024*1024});
  assert.equal(p.status,0,p.stderr);
  return JSON.parse(p.stdout);
}
const app=run(['--bundled-apps-json']).find(a=>a.id==='development.tool-profile');
const view=JSON.parse(app.package).view;
const pageData={total:58,entries:[
  {name:'file',namespace:'system',status:'failed',duration_ms:0,file_path:'private'},
  {namespace:'cli',tool:'file',execution_state:'returned',duration_ms:80},
  {name:'file',namespace:'desktop',status:'running',duration_ms:1000},
  {name:'file',namespace:'cli',status:'state_verified',duration_ms:40},
  {method:'item/completed',params:{item:{type:'mcpToolCall',server:'a',tool:'file',status:'completed',durationMs:300,result:{isError:true}}}},
  {choices:[{message:{tool_calls:[{type:'function',function:{name:'read',arguments:'private'}}]}}]}
]};
const data=JSON.stringify(pageData), profile=run(['--tool-profile','-'],data);
assert.equal(profile.duration_sum_ms,420);
assert.equal(profile.partial,true);
assert.equal(profile.status_counts.failed,2);
(async()=>{
 for(const engine of [chromium,webkit]) {
  const browser=await engine.launch(engine===webkit?{executablePath:process.env.WEBKIT_BIN}:{});
  try {
   const page=await browser.newPage({locale:'zh-TW',viewport:{width:924,height:648}});
   page.setDefaultTimeout(4500);
   const errors=[];
   page.on('pageerror',e=>errors.push(e.message));
   let html=view.html;
   await page.route('**/*',r=>r.fulfill(r.request().url().endsWith('/app.js')?
     {body:view.script,contentType:'text/javascript; charset=utf-8'}:{body:html,contentType:'text/html; charset=utf-8'}));
   await page.addInitScript(()=>Object.defineProperty(navigator,'clipboard',{value:{writeText:text=>{window.tsv=text}}}));
   await page.goto('https://tools.test/');
   assert.equal(await page.isVisible('#current'),false);
   await page.click('#demo');
   assert.equal(await page.textContent('#duration'),'2,457 ms');
   assert.equal(await page.textContent('#coverage'),'已計時 14 / 15');
   assert.equal(await page.locator('#rows tr').count(),4);
   await page.mouse.move(1,1);
   if(process.argv[3])await page.screenshot({path:process.argv[3]+'/'+engine.name()+'-profile.png',fullPage:true});
   await page.click('#reset');
   assert(await page.isDisabled('#copy'));
   assert(await page.evaluate(()=>document.activeElement.id==='data'));
   for(const [button,source,total,events] of [['codexDemo','Codex JSONL',3,5],['localDemo','LocalAI SSE',2,3]]){
     await page.click('#'+button)
     const input=await page.inputValue('#data')
     const result=run(['--tool-profile','-'],input)
     assert.equal(result.total,total)
     assert.equal(result.stream.events,events)
     assert.equal(await page.textContent('#count'),source+' · '+events+' 事件 · 2 項工具')
     assert.equal(await page.textContent('#duration'),result.timed?result.duration_sum_ms+' ms':'—')
     assert.equal(await page.textContent('#failed'),String(result.status_counts.failed||0))
     if(button==='localDemo')assert.match(await page.textContent('#note'),/僅有模型要求/)
     await page.mouse.move(1,1)
     if(process.argv[3])await page.screenshot({path:process.argv[3]+'/'+engine.name()+'-'+button+'.png',fullPage:true})
     await page.click('#copy')
     const exported=await page.evaluate(()=>window.tsv)
     assert(!exported.includes('arguments')&&!exported.includes('demo'))
     assert.deepEqual(exported.split('\n').slice(1).map(row=>row.split('\t')[0].split(' / ').at(-1)),result.tools.map(t=>t.name))
     await page.fill('#data',JSON.stringify(result))
     await page.click('#copy')
     assert.equal(await page.evaluate(()=>window.tsv),exported)
     const pieces=input.split(button==='codexDemo'?'\n':'\n\n')
     const stream=button==='codexDemo'?[pieces[0],pieces[0],pieces[1]].join('\n'):pieces.slice(0,-1).join('\n\n')
     await page.fill('#data',JSON.stringify({stream,rank_by:'calls'}))
     assert.equal(await page.textContent('#coverage'),'已計時 0 / 2')
     assert.match(await page.textContent('#note'),/不完整/)
     assert.equal(await page.inputValue('#rank'),'calls')
     await page.fill('#data',button==='codexDemo'?pieces[0]+'\n'+pieces[0].replace('search','private'):pieces[0])
     assert.equal(await page.getAttribute('#data','aria-invalid'),'true')
     assert.match(await page.getAttribute('#data','aria-describedby'),/status/)
     assert.match(await page.textContent('#status'),/串流格式/)
     assert(await page.isDisabled('#copy'))
     await page.click('#reset')
     assert.equal(await page.getAttribute('#data','aria-invalid'),'false')
     assert(!/status/.test(await page.getAttribute('#data','aria-describedby')))
   }
   await page.fill('#data',data);
   assert((await page.textContent('#count')).includes('這一頁'));
   assert.equal(await page.textContent('#duration'),'420 ms');
   assert.equal(await page.textContent('#p95'),'300 ms');
   assert.equal(await page.textContent('#failed'),'2');
   assert.equal(await page.textContent('#p50'),'中位數 40 ms');
   assert.equal(await page.locator('#rows tr').count(),profile.tool_count);
   await page.click('#copy');
   const tsv=await page.evaluate(()=>window.tsv);
   assert(!tsv.includes('private'));
   const lines=tsv.split('\n').slice(1);
   for(const [i,row] of profile.tools.entries()) {
     const values=lines[i].split('\t');
     assert(values[0].endsWith(row.name));
     assert.deepEqual(values.slice(1,7),[row.total,row.timed,row.status_counts.failed||0,row.p50_ms,row.p95_ms,row.timed?row.duration_sum_ms:null].map(v=>v==null?'':String(v)));
   }
   const entries=Array.from({length:16},(_,i)=>({name:'query_'+i,status:'returned',duration_ms:200+i}));
   for(let i=0;i<4;i++)entries.push({name:'long_total',status:'returned',duration_ms:100});
   for(let i=0;i<6;i++)entries.push({name:'frequent',status:'running'});
   entries.push({name:'broken',status:'failed',file_path:'private'});
   const reports={};
   for(const [mode,first] of Object.entries({duration:'long_total',p95:'query_15',calls:'frequent',failures:'broken'})){
     const raw=JSON.stringify({entries,rank_by:mode});
     const result=reports[mode]=run(['--tool-profile','-'],raw);
     assert.equal(result.tools[0].name,first);
     await page.fill('#data',raw);
     assert.equal(await page.inputValue('#rank'),mode);
     assert.equal(await page.locator('#headers [aria-sort]').count(),1);
     await page.click('#copy');
     assert.deepEqual((await page.evaluate(()=>window.tsv)).split('\n').slice(1).map(s=>s.split('\t')[0]),result.tools.map(t=>t.name));
   }
   await page.fill('#data',JSON.stringify(reports.p95));
   assert(await page.isDisabled('#rank'));
   assert.match(await page.textContent('#note'),/摘要/);
   const winners=new Map(Object.values(reports).flatMap(r=>r.tools.map(t=>[t.name,t])));
   const combined={...reports.duration,extra_tools:Array.from(winners.values()).slice(12)};
   html=view.html.replace('<!--profile-->',JSON.stringify(combined));
   await page.reload();
   await page.click('#current');
   for(const mode of ['p95','calls','failures']){
     await page.selectOption('#rank',mode);
     await page.click('#copy');
     assert.deepEqual((await page.evaluate(()=>window.tsv)).split('\n').slice(1).map(s=>s.split('\t')[0]),reports[mode].tools.map(t=>t.name));
   }
   if(process.argv[3])await page.screenshot({path:process.argv[3]+'/'+engine.name()+'-ranking.png',fullPage:true});
   await page.click('#reset');
   assert.equal(await page.inputValue('#rank'),'duration');
   for(const invalid of ['{"entries":[],"rank_by":"bogus"}','{', '{"name":"=x","status":"failed"}',JSON.stringify(Array(513).fill({name:'test',status:'returned'})), '漢'.repeat(22000)]) {
     await page.fill('#data',invalid);
     assert(await page.isDisabled('#copy'));
     assert.equal(await page.textContent('#duration'),'—');
     assert.equal(await page.locator('#rows tr').count(),0);
   }
   html=view.html.replace('<!--profile-->',JSON.stringify(profile));
   await page.reload();
   await page.click('#current');
   await page.click('#copy');
   assert.equal(await page.evaluate(()=>window.tsv),tsv);
   await page.setViewportSize({width:345,height:620});
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
   assert.equal(await page.locator('#rows tr:first-child td').first().getAttribute('data-label'),'次數');
   assert.equal(await page.locator('#rows tr:first-child td').first().evaluate(td=>getComputedStyle(td,'::before').content),'"次數"');
   await page.locator('.scroll').focus();
   await page.keyboard.press('End');
   await page.waitForFunction(()=>document.querySelector('.scroll').scrollTop>0);
   await page.click('#reset');
   await page.fill('#data',JSON.stringify([{name:'-SUM',status:'returned'}]));
   await page.click('#copy');
   assert((await page.evaluate(()=>window.tsv)).split('\n')[1].startsWith("'-SUM\t"));
   await page.click('#reset');
   await page.click('#compare');
   await page.click('#compareDemo');
   assert.equal(await page.locator('#rows tr').count(),5);
   assert.equal(await page.locator('#rows tr:first-child td[data-ranked]').textContent(),'+408 ms');
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
   if(process.argv[3])await page.screenshot({path:process.argv[3]+'/'+engine.name()+'-narrow.png',fullPage:true});
   await page.setViewportSize({width:1024,height:768});
   if(process.argv[3])await page.screenshot({path:process.argv[3]+'/'+engine.name()+'-compare.png',fullPage:true});
   await page.click('#swap');
   assert.equal(await page.locator('#rows tr:first-child td[data-ranked]').textContent(),'+93 ms');
   const baseEntries=Array.from({length:15},(_,i)=>({name:'read'+i,status:'returned',duration_ms:i<14?30:0,file_path:'private'}))
   const current=baseEntries.map((e,i)=>i===14?{...e,duration_ms:3,status:'failed'}:e)
   await page.fill('#baseline',JSON.stringify(baseEntries))
   await page.fill('#data',JSON.stringify(current))
   for(const mode of ['duration','failures','p95','calls']){
     await page.selectOption('#rank',mode)
     const result=run(['--tool-profile','-'],JSON.stringify({baseline:baseEntries,entries:current,rank_by:mode}))
     assert.deepEqual(await page.locator('#rows th').allTextContents(),result.tools.map(r=>r.name))
     await page.click('#next')
     assert.equal(await page.locator('#rows tr').count(),3)
     await page.click('#previous')
     await page.click('#copy')
     const change=await page.evaluate(()=>window.tsv)
     assert(!change.includes('private'))
     assert.equal(change.split('\n').length,13)
   }
   await page.fill('#baseline','{')
   assert.equal(await page.getAttribute('#baseline','aria-invalid'),'true')
   assert.equal(await page.getAttribute('#data','aria-invalid'),'false')
   assert(await page.isDisabled('#copy'))
   assert.equal(await page.locator('#rows tr').count(),0)
   await page.click('#reset')
   assert(await page.isHidden('#baseline'))
   await page.fill('#data',JSON.stringify({entries:current,baseline:baseEntries}))
   assert.equal(await page.locator('#rows tr:first-child td[data-ranked]').textContent(),'+3 ms')
   await page.fill('#data',JSON.stringify({entries:current,baseline:baseEntries,comparison_offset:5}))
   assert.equal(await page.locator('#rows tr').count(),10)
   await page.click('#previous')
   assert.equal(await page.locator('#rows tr').count(),12)
   assert(await page.isDisabled('#previous'))
   await page.fill('#data',JSON.stringify({entries:current,baseline:baseEntries,comparison_offset:15}))
   assert(await page.isDisabled('#copy'))
   await page.fill('#data',JSON.stringify({entries:[{name:'read',status:'returned',duration_ms:0}],baseline:[{name:'read',status:'returned'}]}))
   assert.equal(await page.locator('#duration').textContent(),'0 ms')
   assert.equal(await page.locator('#rows tr:first-child td[data-ranked]').textContent(),'—')
   for(const locale of ['en','ja','ko']){
     const other=await browser.newPage({locale,viewport:{width:345,height:620}});
     other.on('pageerror',e=>errors.push(e.message));
     await other.setContent(view.html.replace('<script defer src="/app.js"></script>',''));
     await other.addScriptTag({content:view.script});
     await other.click('#localDemo');
     assert.equal(await other.locator('#rows tr').count(),2);
     assert(await other.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
     await other.fill('#data',JSON.stringify({entries}));
     for(const mode of ['p95','calls','failures','duration']){
       await other.selectOption('#rank',mode);
       assert.equal(await other.locator('#rows th').first().evaluate(th=>th.firstChild.textContent),reports[mode].tools[0].name);
       assert(await other.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
     }
     await other.click('#compare');
     await other.click('#compareDemo');
     assert.equal(await other.locator('#rows tr').count(),5);
     assert(await other.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
     await other.close();
   }
   assert.deepEqual(errors,[]);
   console.log(engine.name(),'兩種串流、部分資料、重送與拒絕衝突、錯誤提示、統計、快照、表格、鍵盤與窄視窗通過');
  } finally {await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
