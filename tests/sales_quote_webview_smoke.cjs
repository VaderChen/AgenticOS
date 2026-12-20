// 測試實際套件與 Rust 報表，僅替換 WebView 傳輸和剪貼簿。
"use strict";
const {chromium,webkit}=require("playwright");
const {execFileSync}=require("node:child_process");
const assert=require("node:assert/strict");
const [bin="target/debug/agenticos",dir]=process.argv.slice(2);
const run=(args,input)=>execFileSync(bin,args,{input,encoding:"utf8",maxBuffer:32<<20});
const id="office.sales-quote";
const entry=JSON.parse(run(["--bundled-apps-json"])).find(app=>app.id===id);
const {view}=JSON.parse(entry.package);
(async()=>{
 for(const engine of [webkit,chromium]){
  const browser=await engine.launch({executablePath:engine===webkit?process.env.WEBKIT_BIN:process.env.CHROMIUM_BIN});
  try{
   for(const locale of ["zh-TW","en-US","ja-JP","ko-KR"]){
    const page=await browser.newPage({viewport:{width:960,height:690},locale});
    let saved="",clip="",gate,release,resolveRequest;
    const errors=[];
    page.setDefaultTimeout(7000);
    page.on("pageerror",e=>{errors.push(e);console.error(e)});
    await page.exposeFunction("nativeCall",async message=>{
     if(message.startsWith("table-copy\n")){saved=message;return "S\t新檔"}
     if(message.startsWith("clip\n")){clip=message.slice(5);return "OK"}
     assert(message.startsWith("analysis\n"));
     if(gate){resolveRequest();await gate}
     return run(["--local-tool","--analysis-request"],message.slice(9));
    });
    await page.addInitScript(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{
     documentEditor:{postMessage:m=>window.nativeCall(m)}
    }}}));
    await page.route("**/*",r=>r.fulfill(r.request().url().endsWith("app.js")?
     {body:view.script,contentType:"text/javascript"}:{body:view.html,contentType:"text/html;charset=utf-8"}));
    await page.goto("https://"+id+"/");
    await page.addStyleTag({path:__dirname+"/../linux/webview/controls.css"});
    const total=value=>page.waitForFunction(v=>document.getElementById("total").textContent===v,value);
    const paste=async data=>{
     if(!await page.locator("#importer").evaluate(el=>el.open))await page.click("#importTitle");
     await page.fill("#paste",data);await page.click("#load");
    };
    await total("2646.00");
    assert.equal(await page.textContent("#discount"),"200.00");
    assert.equal(await page.locator("#rows tr").count(),3);
    assert.equal(await page.locator("#rows tr:first-child input").nth(1).inputValue(),"2.5");
    assert.equal(await page.evaluate(()=>document.documentElement.lang.split("-")[0]),locale.split("-")[0]);
    if(dir&&locale==="zh-TW")await page.screenshot({path:dir+"/"+engine.name()+".png",fullPage:true});
    await page.setViewportSize({width:900,height:477});
    assert(await page.evaluate(()=>document.getElementById("total").getBoundingClientRect().bottom<innerHeight &&
       document.querySelector("thead th:last-child").getBoundingClientRect().height<46));
    for(const width of [320,390,768,1000]){
     await page.setViewportSize({width,height:720});
     assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth &&
        [...document.querySelectorAll("button,input,.scroll")].every(el=>el.scrollWidth<=el.clientWidth+1)),locale+" "+width);
     if(dir&&width===390&&locale==="zh-TW")await page.screenshot({path:dir+"/"+engine.name()+"-phone.png",fullPage:true});
    }
    await page.check("#inclusive");
    assert(await page.isDisabled("#export"));
    assert.equal(await page.textContent("#total"),"—");
    await page.click("#run");await total("2520.00");
    assert.equal(await page.textContent("#tax"),"120.00");
    await page.click("#copy");
    assert(clip.endsWith("\t2520.00")&&clip.includes("\t200.00\t1800.00"));
    await page.click("#export");
    assert.equal(saved,"table-copy\ntsv\n"+clip);
    await page.click("#save");
    const draft=saved.slice("table-copy\njson\n".length);
    assert(JSON.parse(draft).inclusive);
    await page.focus("#add");await page.keyboard.press("Enter");
    assert(await page.evaluate(()=>document.activeElement.matches("#rows tr:last-child th input")));
    await page.locator("#rows button").last().click();
    assert.equal(await page.locator("#rows tr").count(),3);
    await paste("=SUM(A1)\t1\t9\n001\t10\t1\t25");
    await total("16.50");
    await page.click("#copy");
    assert(clip.includes("\n'=SUM(A1)\t1.000")&&clip.includes("\n'001\t10.000"));
    await paste("錯誤\t-1\t20");
    await page.waitForSelector("#status.bad");
    assert.equal(await page.textContent("#total"),"16.50");
    assert.equal(await page.locator("#rows tr").count(),2);
    await paste(draft);
    await total("2520.00");
    assert.equal(await page.locator("#rows tr").count(),3);
    if(locale==="zh-TW"){
     await paste(JSON.stringify({customer:"001",reference:"@x",rows:("品".repeat(64)+"\t10\t2\t10\n").repeat(128)}));
     await total("2304.00");
     assert.equal(await page.locator("#rows tr").count(),128);
     assert(await page.isDisabled("#add"));
     await page.click("#copy");await page.waitForSelector("#status.bad");
     await page.click("#export");
     assert(saved.includes("'001")&&saved.includes("'@x")&&saved.endsWith("\t2304.00"));
     gate=new Promise(done=>release=done);
     const ready=new Promise(done=>resolveRequest=done);
     await page.click("#run");await ready;
     await page.fill("#rate","8");
     release();gate=null;
     await page.waitForTimeout(100);
     assert(await page.isDisabled("#save"));
     assert.equal(await page.textContent("#total"),"—");
     await page.click("#run");await total("2488.32");
    }
    assert.deepEqual(errors,[]);
    await page.close();
   }
   console.log(engine.name(),"四語系、鍵盤、320 至 1000 寬度、含稅切換、128 行匯入、失敗保留、草稿、匯出及過期回覆通過");
  }finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
