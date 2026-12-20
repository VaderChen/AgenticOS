// 只模擬剪貼簿與視窗通訊，分析工作由正式 Rust 服務執行。
"use strict";
const pw=require("playwright-core"),cp=require("node:child_process"),assert=require("node:assert/strict");
const [bin="target/debug/agenticos",folder]=process.argv.slice(2);
const apps=JSON.parse(cp.execFileSync(bin,["--bundled-apps-json"],{encoding:"utf8",maxBuffer:32<<20}));
const {view}=JSON.parse(apps.find(a=>a.id==="development.coverage-report").package);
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
     const response=cp.execFileSync(bin,["--local-tool","--analysis-request","--allow","coverage_report"],{input:msg.slice(9),encoding:"utf8"});
     if(delay)await new Promise(done=>setTimeout(done,delay));
     return response;
    });
    await p.addInitScript(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage:window.rpc}}}}));
    await p.route("**/*",r=>r.fulfill(r.request().url().endsWith("app.js")?
     {body:view.script,contentType:"text/javascript"}:{body:view.html,contentType:"text/html;charset=utf-8"}));
    await p.goto("https://development.coverage-report/");
    await p.addStyleTag({path:__dirname+"/../linux/webview/controls.css"});
    const ready=n=>p.waitForFunction(count=>document.querySelectorAll("tbody tr").length===count&&!document.getElementById("copy").disabled,n);
    await ready(5);
    const score=()=>p.locator("#score").textContent();
    const selection=id=>p.locator(id).evaluate(e=>e.value.slice(e.selectionStart,e.selectionEnd));
    assert.equal(await score(),"70.00%");
    assert.deepEqual(await p.locator("#metrics strong").allTextContents(),["3","1","1","1"]);
    assert(!(await p.locator("body").innerText()).includes("undefined"));
    await p.setViewportSize({width:940,height:478});
    assert(await p.evaluate(()=>["#status","#prev","#next","#minimum"].every(id=>
      document.querySelector(id).getBoundingClientRect().bottom<=innerHeight)),locale+" 小型桌面操作列未完整顯示");
    for(const width of [956,760,390,320]){
     await p.setViewportSize({width,height:width>=760?632:780});
     const excess=await p.evaluate(()=>document.documentElement.scrollWidth-innerWidth);
     assert(excess<1,locale+" "+width+" 溢位 "+excess);
     if(folder&&locale==="zh-TW"&&[390,956].includes(width))
      await p.screenshot({path:folder+"/"+engine+width+".png",fullPage:true});
    }
    await p.click("[data-key=regressed]");await ready(1);
    assert.equal(await p.locator("tbody button").textContent(),"src/cart.ts");
    await p.press("tbody button","Enter");
    await p.waitForSelector("tbody [data-change=regressed] button");await ready(1);
    assert.equal(await p.locator("tbody button").textContent(),"8");
    await p.click("tbody button");assert.equal(await selection("#current"),"DA:8,0");
    await p.click("#copy");assert.equal(JSON.parse(copy).items[0].line,8);
    await p.click("#scope");await p.waitForSelector("#scope",{state:"hidden"});await ready(1);
    await p.selectOption("#filter","missing");await ready(1);
    await p.click("tbody button");await p.waitForSelector("[data-change=missing]");
    await p.click("tbody button");assert.equal(await selection("#baseline"),"DA:7,1");
    await p.click("#swap");await ready(10);
    assert.equal(await score(),"77.78%");
    await p.click("#next");await ready(1);
    await p.click("#prev");await ready(10);
    await p.fill("#query","CaRt");await ready(3);
    assert.equal(await score(),"77.78%");
    await p.fill("#baseline","");await p.fill("#query","");
    await p.fill("#minimum","78");await p.press("#minimum","Control+Enter");await ready(9);
    assert(await p.locator("[data-key=regressed]").isDisabled());
    assert(await p.locator("#score.low").count());
    await p.fill("#minimum","200");await p.click("#run");
    assert(await p.locator("#status.error").count());assert(await p.locator("#copy").isDisabled());
    await p.setViewportSize({width:956,height:632});
    await p.fill("#minimum","100");
    const path="<img src=x onerror=alert(1)>"+("名".repeat(300));
    await p.fill("#current","SF:"+path+"\nDA:2,1\nend_of_record");
    await p.selectOption("#view","files");await ready(1);
    assert.equal(await p.locator("tbody button").textContent(),path);
    assert.equal(await p.locator("img").count(),0);
    assert.equal(await score(),"100.00%");
    await p.fill("#current","SF:a\nDA:1,0");await p.click("#run");
    await p.waitForSelector("#status.error");
    assert.equal(await p.locator("tbody tr").count(),0);
    delay=350;await p.click("#example");
    await p.fill("#current","SF:b\nDA:3,1\nend_of_record");
    await p.waitForTimeout(450);
    assert(await p.locator("#copy").isDisabled());assert.equal(await score(),"—");
    assert.deepEqual(errors,[]);await p.close();
   }
   console.log(engine,"四語、四種寬度、檔案與逐行檢視、定位本次及基準、門檻、對調、分頁、搜尋、長路徑和延遲回覆通過");
  }finally{await browser.close();}
 }
})().catch(e=>{console.error(e);process.exitCode=1;});
