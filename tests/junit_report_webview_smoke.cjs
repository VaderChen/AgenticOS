// 只模擬剪貼簿與視窗通訊，分析工作由正式 Rust 服務執行。
"use strict";
const pw=require("playwright-core"),cp=require("node:child_process"),assert=require("node:assert/strict");
const [bin="target/debug/agenticos",folder]=process.argv.slice(2);
const apps=JSON.parse(cp.execFileSync(bin,["--bundled-apps-json"],{encoding:"utf8",maxBuffer:32<<20}));
const {view}=JSON.parse(apps.find(a=>a.id==="development.junit-report").package);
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
     const response=cp.execFileSync(bin,["--local-tool","--analysis-request","--allow","junit_report"],{input:msg.slice(9),encoding:"utf8"});
     if(delay)await new Promise(done=>setTimeout(done,delay));
     return response;
    });
    await p.addInitScript(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage:window.rpc}}}}));
    await p.route("**/*",r=>r.fulfill(r.request().url().endsWith("app.js")?
     {body:view.script,contentType:"text/javascript"}:{body:view.html,contentType:"text/html;charset=utf-8"}));
    await p.goto("https://development.junit-report/");
    await p.addStyleTag({path:__dirname+"/../linux/webview/controls.css"});
    const ready=n=>p.waitForFunction(count=>document.querySelectorAll("tbody tr").length===count&&!document.getElementById("copy").disabled,n);
    await ready(6);
    assert.deepEqual(await p.locator("#metrics strong").allTextContents(),["1","1","1","1"]);
    assert(!(await p.locator("body").innerText()).includes("undefined"));
    for(const width of [956,760,390,320]){
     await p.setViewportSize({width,height:width>=760?632:780});
     const excess=await p.evaluate(()=>document.documentElement.scrollWidth-innerWidth);
     assert(excess<1,locale+" "+width+" 溢位 "+excess);
     if(folder&&locale==="zh-TW"&&[390,956].includes(width))
      await p.screenshot({path:folder+"/"+engine+width+".png",fullPage:true});
    }
    await p.setViewportSize({width:956,height:632});
    await p.click('[data-key="regressed"]');await ready(1);
    await p.click("tbody button");
    assert((await p.locator("#current").evaluate(e=>e.value.slice(e.selectionStart,e.selectionEnd))).includes("checkout"));
    await p.click("#copy");assert.equal(JSON.parse(copy).items[0].message,undefined);
    await p.check("#details");await p.press("#current","Control+Enter");await ready(6);
    assert((await p.locator("tbody").innerText()).includes("Expected 201"));
    await p.click('[data-key="missing"]');await ready(1);await p.click("tbody button");
    assert((await p.locator("#baseline").evaluate(e=>e.value.slice(e.selectionStart,e.selectionEnd))).includes("receipt"));
    await p.click("#swap");await ready(6);
    assert.equal(await p.locator('[data-change="regressed"] button').textContent(),"cart");
    await p.fill("#query","cart");await ready(1);
    assert.equal(await p.locator("tbody button").textContent(),"cart");
    await p.fill("#query","");await ready(6);
    await p.fill("#baseline","");
    const cases=Array.from({length:17},(_,i)=>'<testcase name="驗證🧩'+i+'"/>');
    await p.fill("#current","<testsuite>"+cases.join("")+"</testsuite>");
    await p.click("#run");await ready(8);
    assert(await p.locator('[data-key="fixed"]').isDisabled());
    await p.click("#next");await p.waitForFunction(()=>document.querySelector("tbody button")?.textContent==="驗證🧩8");
    await p.click("tbody tr:first-child button");
    assert.equal(await p.locator("#current").evaluate(e=>e.value.slice(e.selectionStart,e.selectionEnd)),cases[8]);
    await p.click("#next");await ready(1);await p.click("#prev");await ready(8);
    await p.fill("#current","<broken>");
    await p.click("#run");await p.waitForSelector("#status.error");
    assert(await p.locator("#copy").isDisabled());
    delay=240;await p.click("#example");await p.fill("#current","<testsuite/>");
    await p.waitForTimeout(400);
    assert.equal(await p.locator("tbody tr").count(),0);
    assert.deepEqual(errors,[]);
    console.log(engine,locale,"窄窗、篩選、XML 定位、診斷、對調、搜尋、分頁與失效回覆通過");
    await p.close();
   }
  } finally {await browser.close();}
 }
})().catch(e=>{console.error(e);process.exitCode=1;});
