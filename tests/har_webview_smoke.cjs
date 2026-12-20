// 只模擬剪貼簿與視窗通訊，分析工作由正式 Rust 服務執行。
"use strict";
const pw=require("playwright-core"),cp=require("node:child_process"),assert=require("node:assert/strict");
const [bin="target/debug/agenticos",folder]=process.argv.slice(2);
const apps=JSON.parse(cp.execFileSync(bin,["--bundled-apps-json"],{encoding:"utf8",maxBuffer:64<<20}));
const {view}=JSON.parse(apps.find(a=>a.id==="development.har-report").package);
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
     assert(msg.startsWith("analysis\n"));
     const response=cp.execFileSync(bin,["--local-tool","--analysis-request","--allow","har_report"],{input:msg.slice(9),encoding:"utf8"});
     if(delay)await new Promise(done=>setTimeout(done,delay));
     return response;
    });
    await p.addInitScript(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage:window.rpc}}}}));
    await p.route("**/*",r=>r.fulfill(r.request().url().endsWith("app.js")?
     {body:view.script,contentType:"text/javascript"}:{body:view.html,contentType:"text/html;charset=utf-8"}));
    await p.goto("https://development.har-report/");
    await p.addStyleTag({path:__dirname+"/../linux/webview/controls.css"});
    const ready=n=>p.waitForFunction(count=>document.querySelectorAll("tbody tr").length===count&&!document.getElementById("copy").disabled,n);
    await ready(8);
    const shot=async name=>{if(folder&&locale==="zh-TW")await p.screenshot({path:folder+"/"+engine+"-"+name+".png",fullPage:true})};
    const layout=async()=>assert.ok(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth+1&&
        document.querySelector(".tablebox").scrollWidth<=document.querySelector(".tablebox").clientWidth+1),locale+" 溢位");
    await shot("initial");
    for(const height of [478,510]){
     await p.setViewportSize({width:956,height});
     await layout();
     assert.ok(await p.evaluate(()=>document.querySelector("#next").getBoundingClientRect().bottom<=innerHeight),"分頁列超出視窗");
    }
    await shot("short");
    assert.deepEqual(await p.locator("#metrics strong").allTextContents(),["8","1","1","6","1"]);
    assert.ok(!(await p.innerText("body")).includes("undefined"));
    assert.ok((await p.locator("#p95").textContent()).includes("1,480"));
    await p.click("[data-filter=failed]");await ready(1);
    await p.press("tbody button","Enter");await p.waitForSelector("dl");
    assert.equal(await p.locator("dd").count(),8);assert.ok((await p.innerText("tbody")).includes("429"));
    await shot("detail");await p.click("[data-filter=regressed]");await ready(1);
    assert.equal(await p.locator("tbody td:last-child").textContent(),"+660 ms");
    await p.click("tbody button");await ready(2);
    await p.click("#scope");await ready(8);
    for(const width of [956,760,680,390,320]){
     await p.setViewportSize({width,height:700});await layout();if(width===390)await shot("narrow");
    }
    await p.selectOption("#filter","missing");await ready(1);
    assert.ok(await p.locator("tbody button").isDisabled());
    await p.click("[data-view=requests]");await ready(8);
    await p.setViewportSize({width:956,height:632});
    await p.click("#open");await p.waitForSelector("#editor");await shot("editor");
    const row=(n)=>({startedDateTime:new Date(400+n*10).toISOString(),time:1200,
     request:{method:"POST",url:"https://user:PRIVATE@demo.test/v1/chat/completions?PRIVATE#PRIVATE",
        headers:[{name:"secret",value:"PRIVATE"}]},response:{status:n===0?500:200,bodySize:9,content:{text:"PRIVATE".repeat(2000)}},
        timings:{blocked:-1,dns:-1,connect:42,ssl:30,send:1,wait:857,receive:300}});
    await p.fill("#current",JSON.stringify({log:{entries:Array.from({length:12},(_,n)=>row(n))}}));
    await p.click("#run");await ready(10);
    assert.equal(await p.locator("[data-filter=regressed]").isDisabled(),true);
    await p.click("#next");await ready(2);await p.click("#copy");
    assert.equal(JSON.parse(copy).offset,10);assert.ok(!/PRIVATE|demo.test/.test(copy));
    await p.click("#prev");await ready(10);
    await p.click("#open");await p.check("#paths");await p.click("#run");await ready(10);
    copy="";await p.click("#copy");
    assert.ok(!copy.includes("PRIVATE")&&copy.includes("demo.test"));
    delay=120;await p.click("[data-filter=failed]");await p.click("[data-filter=ai]");
    await ready(10);delay=0;
    assert.equal(await p.inputValue("#filter"),"ai");
    await p.fill("#query","no match");await ready(0);await p.fill("#query","chat");await ready(10);
    await p.click("#open");await p.click("#clear");
    assert.equal(await p.inputValue("#current"),"");assert.ok(await p.isDisabled("#copy"));
    await p.fill("#current","!");await p.click("#run");await p.waitForSelector("#notice.error");
    assert.deepEqual(errors,[]);
    console.log(engine,locale,"分段、基準、端點、隱私、快速切換、搜尋、分頁、清除與窄視窗通過");
    await p.close();
   }
  }finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
