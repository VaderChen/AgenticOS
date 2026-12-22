// 只模擬剪貼簿與視窗通訊，分析工作由正式 Rust 服務執行。
"use strict";
const pw=require("playwright-core"),cp=require("node:child_process"),assert=require("node:assert/strict");
const [bin="target/debug/agenticos",folder]=process.argv.slice(2);
const apps=JSON.parse(cp.execFileSync(bin,["--bundled-apps-json"],{encoding:"utf8",maxBuffer:64<<20}));
const {view}=JSON.parse(apps.find(a=>a.id==="development.trace-report").package);
(async()=>{
 for(const engine of ["webkit","chromium"]){
  const browser=await pw[engine].launch(engine==="webkit"?{executablePath:process.env.WEBKIT_BIN}:{});
  try{
   for(const locale of ["zh-TW","en-US","ja-JP","ko-KR"]){
    const p=await browser.newPage({locale,viewport:{width:956,height:632}});
    p.setDefaultTimeout(6000);
    const errors=[];let copy="",delay=0;
    p.on("pageerror",e=>errors.push(e.message));
    await p.exposeFunction("rpc",async msg=>{
     if(msg.startsWith("clip\n")){copy=msg.slice(5);return "OK";}
     assert(!msg.includes("PRIVATE"));
     assert(msg.startsWith("analysis\n"));
     const response=cp.execFileSync(bin,["--local-tool","--analysis-request","--allow","trace_report"],{input:msg.slice(9),encoding:"utf8"});
     if(delay)await new Promise(done=>setTimeout(done,delay));
     return response;
    });
    await p.addInitScript(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage:window.rpc}}}}));
    await p.route("**/*",r=>r.fulfill(r.request().url().endsWith("app.js")?
     {body:view.script,contentType:"text/javascript"}:{body:view.html,contentType:"text/html;charset=utf-8"}));
    await p.goto("https://development.trace-report/");
    await p.addStyleTag({path:__dirname+"/../linux/webview/controls.css"});
    const ready=n=>p.waitForFunction(count=>document.querySelectorAll("tbody tr").length===count&&!document.getElementById("copy").disabled,n);
    const shot=async name=>{if(folder&&locale==="zh-TW")await p.screenshot({path:folder+"/"+engine+"-"+name+".png",fullPage:true})};
    const layout=async()=>assert.ok(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth+1&&
        document.querySelector(".tablebox").scrollWidth<=document.querySelector(".tablebox").clientWidth+1),locale+" 溢位");
    await ready(10);await layout();await shot("timeline");
    await p.setViewportSize({width:956,height:510});await layout();await shot("compact");
    assert(await p.locator(".tablebox").evaluate(el=>el.clientHeight>=260));
    await p.setViewportSize({width:956,height:632});
    assert.equal(await p.innerText("#span"),"64 ms");
    assert.equal(await p.innerText("#regress"),"2");
    assert.equal(await p.locator(".piece").count(),10);
    await p.locator("tbody button").first().focus();await p.keyboard.press("Enter");
    assert.equal(await p.locator("tbody dl").count(),1);
    await p.keyboard.press("Space");assert.equal(await p.locator("tbody dl").count(),0);
    await p.click("[data-filter=regressed]");await ready(2);await layout();await shot("compare");
    assert((await p.innerText("tbody")).includes("+9 ms"));
    await p.click("tbody button");await ready(2);assert(await p.isVisible("#scope"));
    await p.click("#threads");await ready(3);await layout();
    await p.click("tbody button");await ready(6);assert(await p.isVisible("#scope"));
    await p.click("#scope");await ready(3);
    await p.click("[data-filter=slow]");await ready(4);
    await p.setViewportSize({width:375,height:670});await layout();await shot("mobile");
    await p.click("#open");await layout();
    const events=Array.from({length:27},(_,i)=>({name:i===0?"<img src=x>":i%2?"build":"decode",ph:"X",pid:0,tid:0,ts:100*i,dur:75,args:{secret:"PRIVATE"}}));
    const current=JSON.stringify({traceEvents:events});
    await p.fill("#current",current);
    await p.press("#current","Control+Enter");await ready(12);await layout();
    assert.equal(await p.locator("img").count(),0);
    assert((await p.innerText("tbody")).includes("<img src=x>"));
    await p.click("#next");await p.waitForFunction(()=>document.getElementById("range").textContent.startsWith("13–24"));
    await p.click("#next");await ready(3);await p.click("#prev");await ready(12);
    delay=300;await p.fill("#query","decode");await p.waitForFunction(()=>document.querySelector("#copy").disabled);
    await p.waitForTimeout(240);await p.fill("#query","build");await ready(12);
    assert.equal(await p.innerText("#range"),"1–12 / 13");
    await p.click("#copy");await p.waitForFunction(()=>document.querySelector("#notice").textContent!=="");
    assert.equal(JSON.parse(copy).matched,13);
    delay=0;
    await p.click("#open");await p.check("#redact");await p.press("#current","Control+Enter");
    await ready(12);assert(await p.isDisabled("#query"));assert(!(await p.innerText("tbody")).includes("build"));
    await p.click("#open");await p.fill("#current",JSON.stringify({profile:[{elapsed_us:125}],result:"PRIVATE"}));
    await p.press("#current","Control+Enter");await ready(1);
    assert((await p.innerText("#span")).includes("125"));
    await p.click("#open");await p.fill("#current","{");await p.press("#current","Control+Enter");
    assert(await p.isDisabled("#copy"));assert(await p.isVisible("#notice.error"));assert.equal(await p.locator("tbody tr").count(),0);
    await p.click("#clear");await p.click("#example");await ready(10);
    assert(!((await p.innerText("body")).includes("undefined")));
    assert.deepEqual(errors,[]);await p.close();console.log(engine,locale,"檢視、篩選、深入、鍵盤、分頁、延遲搜尋、隱私與窄視窗通過");
   }
  }finally{await browser.close()}
 }
})().catch(error=>{console.error(error);process.exitCode=1});
