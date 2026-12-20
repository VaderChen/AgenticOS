'use strict';
const assert=require('node:assert/strict');
const {execFileSync}=require('node:child_process');
const {chromium,webkit}=require('playwright');
const bin=process.argv[2]||'target/debug/agenticos';
function run(args,input=''){
 return execFileSync(bin,args,{encoding:'utf8',maxBuffer:32*1024*1024,input}).trim();
}
const id='office.gantt',tool='project_schedule';
const pkg=JSON.parse(JSON.parse(run(['--bundled-apps-json'])).find(a=>a.id===id).package);
for(const query of ['專案甘特圖','app:'+id]){
 assert.equal(JSON.parse(run(['--find-tools',query,'--limit','1','--json'])).matches[0].tool.name,tool);
}
(async()=>{
 for(const engine of [chromium,webkit]){
  const browser=await engine.launch(engine===webkit?{executablePath:process.env.WEBKIT_BIN}:{});
  try{
   const page=await browser.newPage({locale:'zh-TW',viewport:{width:940,height:670}});
   page.setDefaultTimeout(4000);
   const errors=[];page.on('pageerror',e=>errors.push(e.message));
   await page.route('**/*',r=>r.fulfill(r.request().url().endsWith('/app.js')?{body:pkg.view.script,contentType:'text/javascript; charset=utf-8'}:{body:pkg.view.html,contentType:'text/html; charset=utf-8'}));
   await page.goto('https://gantt.test/');
   await page.evaluate(()=>Object.defineProperty(navigator,'clipboard',{value:{writeText:s=>window.tsv=s}}));
   await page.click('#demo');
   await page.fill('#start','2026-12-18');
   await page.click('#json');
   const request=await page.evaluate(()=>window.tsv);
   const result=JSON.parse(run(['--project-schedule'],request));
   assert.deepEqual(JSON.parse(run(['--local-tool',tool],JSON.stringify({request}))),result);
   const msgs=[{id:1,method:'initialize',params:{protocolVersion:'2025-11-25',capabilities:{},clientInfo:{name:'smoke',version:'1'}}},{method:'notifications/initialized'},{id:2,method:'tools/call',params:{name:tool,arguments:{request}}}];
   const reply=run(['--mcp'],msgs.map(m=>JSON.stringify({jsonrpc:'2.0',...m})).join('\n')+'\n');
   assert.deepEqual(JSON.parse(reply.split('\n').at(-1)).result.structuredContent,result);
   async function parity(){
    await page.click('#json');
    const json=await page.evaluate(()=>window.tsv);
    const plan=JSON.parse(run(['--project-schedule','-'],json));
    assert.equal(await page.textContent('#finish'),plan.finish);
    assert.equal(await page.textContent('#days'),String(plan.days));
    assert.equal(await page.locator('.bar .key').count(),plan.critical_count);
    assert.deepEqual(await page.locator('#tasks tr').evaluateAll(rows=>rows.map(r=>Array.from(r.cells).slice(2).map(c=>c.textContent))),
      plan.tasks.map(r=>[r.start,r.finish,String(r.slack)]));
   }
   await parity();
   if(process.argv[3])await page.screenshot({path:process.argv[3]+'/'+engine.name()+'.png'});
   await page.click('#copy');
   assert.equal((await page.evaluate(()=>window.tsv)).split('\n').length,7);
   await page.uncheck('#weekdays');
   await parity();
   await page.fill('#start','2028-02-26');
   await page.check('#weekdays');
   await page.fill('#rows','D\t交付\t1\tB,C\nC\t=3+4\t1\tA\nA\t開始\t2\nB\t測試\t4\tA');
   await parity();
   await page.click('#copy');
   assert((await page.evaluate(()=>window.tsv)).includes("'=3+4"));
   await page.setViewportSize({width:350,height:550});
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
   for(const text of ['A\t循環\t2\tB\nB\t測試\t2\tA','A\t任務\t2\tZ','A\t重複\t1\nA\t同名\t2']){
    await page.fill('#rows',text);
    assert(await page.isDisabled('#copy'));
    assert.equal(await page.locator('#tasks tr').count(),0);
   }
   await page.click('#reset');
   await page.focus('#rows');
   await page.keyboard.type('A');
   await page.keyboard.press('Tab');
   await page.keyboard.type('Manual');
   await page.keyboard.press('Tab');
   await page.keyboard.type('1');
   await parity();
   // 64 個任務的 GUI 顯示完整圖表，Agent 依分頁逐批取回相同日期。
   const chain=Array.from({length:64},(_,i)=>[i+1,'Work '+i,1,i||''].join('\t')).join('\n');
   await page.fill('#rows',chain);
   assert.equal(await page.locator('#tasks tr').count(),64);
   await page.click('#json');
   const args=JSON.parse(await page.evaluate(()=>window.tsv));
   const all=[];
   do{
    const part=JSON.parse(run(['--local-tool',tool],JSON.stringify({request:JSON.stringify(args)})));
    all.push(...part.tasks.map(v=>v.finish));
    args.offset=part.next_offset;
   }while(args.offset!==null);
   assert.deepEqual(await page.locator('#tasks tr').evaluateAll(rows=>rows.map(r=>r.cells[3].textContent)),all);
   assert.deepEqual(errors,[]);
   console.log(engine.name(),'甘特圖、工作日、關鍵任務、匯出、CLI、MCP 及窄視窗通過');
  }finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
