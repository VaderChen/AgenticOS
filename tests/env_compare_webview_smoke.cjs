// 使用封裝版和正式分析指令，只模擬 WebKit 訊息與剪貼簿。
"use strict";
const pw=require("playwright-core"),cp=require("node:child_process"),assert=require("node:assert/strict");
const [bin="target/debug/agenticos",dir]=process.argv.slice(2);
const apps=JSON.parse(cp.execFileSync(bin,["--bundled-apps-json"],{encoding:"utf8",maxBuffer:32<<20}));
const {view}=JSON.parse(apps.find(a=>a.id==="development.env-compare").package);
(async()=>{
for(const engine of ["webkit","chromium"]){
 const browser=await pw[engine].launch(engine==="webkit"?{executablePath:process.env.WEBKIT_BIN}:{});
 try {
  for(const locale of ["zh-TW","en-US","ja-JP","ko-KR"]){
   const page=await browser.newPage({locale,viewport:{width:950,height:625}});
   page.setDefaultTimeout(5000);
   let copied="",delay=0;
   const errors=[];
   page.on("pageerror",e=>errors.push(e.message));
   await page.exposeFunction("sendMsg",async msg=>{
    if(msg.startsWith("clip\n")){copied=msg.slice(5);return "OK"}
    assert(msg.startsWith("analysis\n"));
    const out=cp.execFileSync(bin,["--local-tool","--analysis-request","--allow","env_compare"],{input:msg.slice(9),encoding:"utf8"});
    assert(!out.includes("不可複製的值"));
    if(delay)await new Promise(r=>setTimeout(r,delay));
    return out;
   });
   await page.addInitScript(()=>Object.defineProperty(window,"webkit",{value:{
     messageHandlers:{documentEditor:{postMessage:window.sendMsg}}
   }}));
   await page.route("**/*",route=>route.fulfill(route.request().url().endsWith("app.js")?
     {body:view.script,contentType:"text/javascript"}:{body:view.html,contentType:"text/html;charset=utf-8"}));
   await page.goto("https://local.test/");
   const rows=page.locator("tbody tr");
   const waitRows=async n=>page.waitForFunction(n=>document.querySelectorAll("tbody tr").length===n&&!document.querySelector("#run").disabled,n);
   const filter=async key=>page.click('[data-filter="'+key+'"]');
   await waitRows(5);
   assert.equal(await page.locator("[data-filter=review] strong").textContent(),"5");
   assert.equal(await page.locator("tr[data-key=PORT] td:last-child").textContent(),"2 · 3");
   if(dir&&locale==="zh-TW")await page.screenshot({path:dir+"/"+engine+"-desktop.png"});
   await filter("duplicates");await waitRows(1);
   await page.locator("tbody button").last().focus();
   await page.keyboard.press("Enter");
   assert.equal(await page.evaluate(()=>{const e=document.activeElement;return e.value.slice(e.selectionStart,e.selectionEnd)}),"PORT");
   await page.click("#swap");await waitRows(5);
   assert.equal(await page.locator("tr[data-key=REGION]").getAttribute("data-state"),"extra");
   await page.fill("#base","A=不可複製的值\nB=one");
   await page.fill("#target","A=other\nA=two\nC=3");
   assert.equal(await rows.count(),0);
   await page.click("#run");await waitRows(3);
   await page.click("#copy");
   await page.waitForFunction(()=>document.querySelector("#status").textContent.indexOf("/")<0);
   assert.equal(JSON.parse(copied).summary.duplicates,1);
   assert(!copied.includes("不可複製的值"));
   await page.setViewportSize({width:355,height:730});
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
   assert.equal(await page.locator("thead").evaluate(e=>getComputedStyle(e).display),"none");
   if(dir&&locale==="zh-TW")await page.screenshot({path:dir+"/"+engine+"-narrow.png",fullPage:true});
   await page.fill("#base","BAD=1\n不可複製的值");
   await page.click("#run");await page.waitForSelector("#status.error");
   assert(!(await page.locator("#status").textContent()).includes("不可複製的值"));
   assert(await page.isDisabled("#copy"));
   await page.fill("#base",Array.from({length:25},(_,i)=>"KEY"+String(i).padStart(2,"0")+"=x").join("\n"));
   await page.fill("#target","");
   await page.click("#run");await waitRows(12);
   await page.click("#next");await page.waitForSelector("tr[data-key=KEY12]");
   await page.click("#next");await waitRows(1);
   assert.equal(await rows.first().getAttribute("data-key"),"KEY24");
   await page.click("#prev");await waitRows(12);
   delay=220;
   await page.click("#run");await page.fill("#base","X=5");
   await page.waitForTimeout(340);
   assert.equal(await rows.count(),0);
   assert(await page.isDisabled("#copy"));
   await page.click("#clear");
   assert.equal(await page.inputValue("#base"),"");
   assert.deepEqual(errors,[]);
   console.log(engine,locale,"比對、篩選、定位、對調、複製、窄視窗、錯誤、分頁及舊回覆通過");
   await page.close();
  }
 }finally{await browser.close()}
}
})().catch(e=>{console.error(e);process.exitCode=1});
