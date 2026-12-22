// 使用已打包的套件和正式工具服務，測試視窗與剪貼簿橋接。
"use strict";
const pw=require("playwright-core"),cp=require("node:child_process"),assert=require("node:assert/strict");
const [bin="target/debug/agenticos",folder]=process.argv.slice(2);
const apps=JSON.parse(cp.execFileSync(bin,["--bundled-apps-json"],{encoding:"utf8",maxBuffer:32<<20}));
const {view}=JSON.parse(apps.find(a=>a.id==="development.test-stability").package);
(async()=>{
 for(const engine of ["webkit","chromium"]){
  const browser=await pw[engine].launch(engine==="webkit"?{executablePath:process.env.WEBKIT_BIN}:{});
  try{
   for(const locale of ["zh-TW","en-US","ja-JP","ko-KR"]){
    const p=await browser.newPage({locale,viewport:{width:956,height:632}});
    p.setDefaultTimeout(8000);
    let copy="",delay=0;
    const errors=[];
    p.on("pageerror",e=>errors.push(e.message));
    await p.exposeFunction("rpc",async msg=>{
     if(msg.startsWith("clip\n")){copy=msg.slice(5);return "OK";}
     if(msg==="report-open")return "D\t測試.xml\n<testsuite><testcase name='匯入'/></testsuite>";
     assert(msg.startsWith("analysis\n"));
     const response=cp.execFileSync(bin,["--local-tool","--analysis-request","--allow","test_stability"],{input:msg.slice(9),encoding:"utf8"});
     if(delay)await new Promise(done=>setTimeout(done,delay));
     return response;
    });
    await p.addInitScript(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage:window.rpc}}}}));
    await p.route("**/*",r=>r.fulfill(r.request().url().endsWith("app.js")?
     {body:view.script,contentType:"text/javascript"}:{body:view.html,contentType:"text/html;charset=utf-8"}));
    await p.goto("https://development.test-stability/");
    await p.addStyleTag({path:__dirname+"/../linux/webview/controls.css"});
    const ready=n=>p.waitForFunction(count=>document.querySelectorAll("tbody tr").length===count&&!document.getElementById("copy").disabled,n);
    await ready(7);
    assert.deepEqual(await p.locator("#metrics strong").allTextContents(),["2","1","2","1"]);
    assert(!(await p.locator("body").innerText()).includes("undefined"));
    if(locale==="zh-TW" && process.env.TEST_AXE){
     await p.addScriptTag({path:process.env.TEST_AXE});
     const issues=await p.evaluate(async()=> (await axe.run()).violations.map(v=>[v.id,v.nodes[0].target,v.nodes[0].failureSummary]));
     console.log(engine,"無障礙檢查",JSON.stringify(issues).slice(0,600));
     assert.equal(issues.length,0);
    }
    for(const width of [956,760,390,320]){
     await p.setViewportSize({width,height:width>=760?632:780});
     const excess=await p.evaluate(()=>document.documentElement.scrollWidth-innerWidth);
     assert(excess<1,locale+" "+width+" 溢位 "+excess);
     if(folder&&locale==="zh-TW"&&[390,956].includes(width))
      await p.screenshot({path:folder+"/"+engine+width+".png",fullPage:true});
    }
    await p.setViewportSize({width:956,height:478});
    assert(await p.locator("footer").evaluate(e=>e.getBoundingClientRect().bottom<=innerHeight),locale+" 翻頁列超出畫面");
    await p.setViewportSize({width:956,height:632});
    await p.focus('[data-filter="unstable"]');await p.keyboard.press("Enter");await ready(2);
    await p.click("tbody button[data-state=failed]");await p.waitForSelector("dialog[open]");
    assert((await p.locator("#xml").evaluate(e=>e.value.slice(e.selectionStart,e.selectionEnd))).includes("failure"));
    await p.keyboard.press("Escape");
    await p.click("#copy");assert.equal(JSON.parse(copy).summary.unstable,2);
    await p.click("#edit");
    delay=100;
    await p.evaluate(()=>{document.querySelector("#cancel").click();document.querySelector('[data-filter=streak]').click();});
    await ready(1);delay=0;
    assert((await p.locator("tbody").innerText()).includes("refund"));
    await p.fill("#query","no match");await ready(0);
    await p.fill("#query","order");await ready(1);
    await p.click("#edit");await p.click("#clear");await p.click("#run");
    assert((await p.locator("#message").innerText()).length>0);
    await p.click("#open");await p.waitForFunction(()=>document.querySelector("#xml").value.includes("匯入"));
    const xml=prefix=>"<testsuite>"+Array.from({length:14},(_,i)=>"<testcase name='"+prefix+i+"'/>").join("")+"</testsuite>";
    await p.fill("#xml",xml("case"));await p.selectOption("#which","1");await p.fill("#xml","<bad/>");
    await p.press("#xml","Control+Enter");
    await p.waitForFunction(()=>document.querySelector("#message").textContent.length>0);
    await p.fill("#xml",xml("case").replace("/>"," ><error/></testcase>"));
    await p.click("#add");await p.fill("#xml",xml("case"));await p.click("#earlier");
    assert.equal(await p.inputValue("#which"),"1");
    await p.click("#later");await p.click("#run");await ready(10);
    await p.click("#copy");assert.equal(JSON.parse(copy).summary.unstable,1);
    await p.click("#next");await ready(4);await p.click("#prev");await ready(10);
    await p.click("#edit");await p.click("#remove");await p.click("#cancel");await p.click("#copy");
    assert.equal(JSON.parse(copy).summary.runs,3);
    delay=350;
    await p.click("#edit");await p.click("#example");await p.click("#run");await p.click("#cancel");
    await p.waitForTimeout(480);await ready(10);
    assert.deepEqual(errors,[]);
    console.log(engine,locale,"鍵盤篩選、定位、錯誤修正、調序、分頁、取消和遲到回覆通過");
    await p.close();
   }
  }finally{await browser.close();}
 }
})().catch(error=>{console.error(error);process.exitCode=1;});
