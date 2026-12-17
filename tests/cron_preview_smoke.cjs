"use strict";
const assert=require("node:assert/strict");
const {execFileSync,spawnSync}=require("node:child_process");
const {chromium,webkit}=require("playwright");
const bin=process.argv[2];
const run=(args,input)=>execFileSync(bin,args,{input,encoding:"utf8",maxBuffer:32*1024*1024,timeout:15000});
const name="cron_preview";
const app=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="development.cron-preview").package);
const request={expression:"0 9 * * MON-FRI",after:"2026-12-18T09:00",count:"8"};
const cli=({expression,after,count})=>JSON.parse(run(["--cron-preview",expression,after,count]));
const result=cli(request);
assert.equal(result.runs[0],"2026-12-21T09:00");
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify(request)])),result);
for(const label of Object.values(app.name)){
  const query=JSON.parse(run(["--find-tools","app:"+label,"--json"]));
  assert(query.matches.some(x=>x.tool.name===name),label);
}
const reverse={...request,count:"-8"},prior=cli(reverse);
assert.deepEqual(prior.runs.slice(0,5),["2026-12-17T09:00","2026-12-16T09:00","2026-12-15T09:00","2026-12-14T09:00","2026-12-11T09:00"]);
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify(reverse)])),prior);
assert.deepEqual(cli({expression:"0 0 29 FEB *",after:"2104-02-29T00:00",count:"-2"}).runs,["2096-02-29T00:00","2092-02-29T00:00"]);
assert.deepEqual(cli({expression:"0,30 8,9 * * *",after:"2024-01-01T09:30",count:"-4"}).runs,
 ["2024-01-01T09:00","2024-01-01T08:30","2024-01-01T08:00","2023-12-31T09:30"]);
const lower=cli({expression:"@daily",after:"0001-01-02T00:00",count:"-2"});
assert(!lower.complete);assert.deepEqual(lower.runs,["0001-01-01T00:00"]);
for(const n of ["0","-0","--2","-33","-1.5","-"])
 assert.notEqual(spawnSync(bin,["--cron-preview",request.expression,request.after,n]).status,0);
for(const q of ["回推排程時間","previous cron runs","前回の実行予定","이전 예약 시각"])
 assert.equal(JSON.parse(run(["--find-tools",q,"--limit","1","--json"])).matches[0].tool.name,name);
for(const [request,result] of [[reverse,prior],[{...reverse,count:"8"},cli({...reverse,count:"8"})]])
for(const opts of [["--allow",name],["--allow",name,"--defer-tools"],["--desktop-agent"]]){
  const params={name,arguments:request};
  const messages=[
    {method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},
    {method:"notifications/initialized"},
    {method:"tools/call",id:2,params:opts.includes("--defer-tools")?{name:"agenticos.call",arguments:params}:params}
  ];
  const reply=run(["--mcp",...opts],messages.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n");
  assert.deepEqual(JSON.parse(reply.trim().split("\n").pop()).result.structuredContent,result);
}
const cases=[request,...["0 0 29 FEB *","0,15,45 9-15/2 * JAN,MAR MON-FRI","@weekly","@annually","5 6 1 * 7","0 0 30 feb *","*/5 * * * *"].map(expression=>({...request,expression}))];
const examples=cases.map(args=>({...args,...cli(args)}));
const bad=["* * * *","*/0 * * * *","@reboot","0 0 * * 7-3","60 * * * *","0 0 * * * echo"];
for(const rule of bad)assert.notEqual(spawnSync(bin,["--cron-preview",rule,request.after]).status,0);
console.log("排程 CLI、四語工具探索、一般與延遲 MCP、桌面 Agent 介面通過。");
(async()=>{
 for(const engine of [chromium,webkit]){
  const browser=await engine.launch(engine===webkit?{executablePath:process.env.WEBKIT_BIN}:{});
  try{
   for(const locale of ["zh-TW","en","ja","ko"]){
    const page=await browser.newPage({locale,viewport:{width:840,height:600}});
    page.setDefaultTimeout(3500);
    const errors=[];
    page.on("pageerror",e=>errors.push(e.message));
    await page.route("**/*",r=>r.fulfill(r.request().url().endsWith("/app.js")?{body:app.view.script,contentType:"text/javascript; charset=utf-8"}:{body:app.view.html,contentType:"text/html; charset=utf-8"}));
    await page.goto("https://cron.test/");
    assert.equal(await page.title(),app.name[locale]);
    await page.fill("#after",request.after);
    for(const entry of locale==="zh-TW"?examples:[examples[0]]){
     await page.fill("#expression",entry.expression);
     assert(await page.isDisabled("#copy"));
     await page.press("#expression","Enter");
     assert.deepEqual(await page.locator("time").evaluateAll(all=>all.map(t=>t.dateTime)),entry.runs,entry.expression);
     if(!entry.runs.length){assert(await page.isDisabled("#copy"));continue}

    }
    await page.setViewportSize({width:320,height:640});
    assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
    await page.evaluate(()=>Object.defineProperty(window,"webkit",{configurable:true,value:{messageHandlers:{documentEditor:{postMessage(text){window.report=text;return "OK"}}}}}));
    await page.selectOption("#preset","0 9 * * MON-FRI");
    await page.click("#preview");
    await page.click("#copy");
    assert.equal(await page.evaluate(()=>window.report),"clip\n"+result.runs.join("\n"));
    const times=()=>page.locator("time").evaluateAll(all=>all.map(t=>t.dateTime));
    for(const [mode,sign] of [["previous",-1],["next",1]]){
      await page.selectOption("#direction",mode);
      assert(await page.isDisabled("#copy"));
      await page.click("#preview");
      const expected=cli({...request,count:String(sign*16)}).runs;
      assert.deepEqual(await times(),expected.slice(0,8));
      assert(await page.isDisabled("#back"));
      await page.click("#more");
      assert.deepEqual(await times(),expected.slice(8));
      await page.click("#copy");
      assert.equal(await page.evaluate(()=>window.report),"clip\n"+expected.slice(8).join("\n"));
      assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      await page.click("#back");
      assert.deepEqual(await times(),expected.slice(0,8));
      if(process.env.SHOT&&engine===chromium&&locale==="zh-TW"&&sign<0){
        await page.setViewportSize({width:840,height:600});
        await page.screenshot({path:process.env.SHOT,fullPage:true});
        await page.setViewportSize({width:320,height:640});
      }
    }
    await page.selectOption("#direction","previous");
    await page.fill("#expression","@daily");
    await page.fill("#after","0001-01-10T00:00");
    await page.click("#preview");await page.click("#more");
    assert.deepEqual(await times(),lower.runs);
    assert(await page.isDisabled("#more"));
    await page.click("#back");
    assert.equal((await times())[0],"0001-01-09T00:00");
    await page.fill("#after","2104-02-29T00:00");
    await page.fill("#expression","0 0 29 FEB *");
    await page.click("#preview");
    assert.deepEqual(await times(),cli({expression:"0 0 29 FEB *",after:"2104-02-29T00:00",count:"-8"}).runs);
    for(const rule of bad){
      await page.fill("#expression",rule);
      assert.equal(await page.textContent("#error"),"");
      await page.click("#preview");
      assert.equal(await page.getAttribute("#expression","aria-invalid"),"true");
      assert.equal(await page.locator("li").count(),0);
    }
    assert.deepEqual(errors,[]);
    await page.close();
   }
   console.log(engine.name()+" 四語、窄視窗、鍵盤、日期比對與剪貼簿通過。");
  } finally {await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
