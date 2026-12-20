// 測試實際套件與 Rust 報表，僅替換 WebView 傳輸和剪貼簿。
"use strict";
const {chromium,webkit}=require("playwright");
const {execFileSync}=require("node:child_process");
const assert=require("node:assert/strict");
const [bin="target/debug/agenticos",dir]=process.argv.slice(2);
const run=(args,input)=>execFileSync(bin,args,{input,encoding:"utf8",maxBuffer:32<<20});
const id="office.expense-claim";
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
    const check=async (key,value)=>page.waitForFunction(([k,v])=>document.getElementById(k).textContent===v,[key,value]);
    const enter=async text=>{
     if(!await page.locator("#importer").evaluate(el=>el.open))await page.click("#importTitle");
     await page.fill("#paste",text);
     await page.click("#load");
    };
    const calc=()=>page.click("#run");
    const fit=async width=>{
     await page.setViewportSize({width,height:720});
     assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth&&
      document.querySelector(".scroll").scrollWidth<=document.querySelector(".scroll").clientWidth+1),locale+" "+width);
    };
    await check("due","150.00");await check("total","2630.00");await check("pending","180.00");
    assert.equal(await page.evaluate(()=>document.documentElement.lang.split("-")[0]),locale.split("-")[0]);
    for(const width of [960,821,390,320,1000]){
     await fit(width);
     if(dir&&locale==="zh-TW"&&[390,1000].includes(width))
      await page.screenshot({path:dir+"/"+engine.name()+width+".png",fullPage:true});
    }
    await page.click("#missing");
    assert(await page.evaluate(()=>document.activeElement===document.querySelector("#rows tr:last-child input[name=receipt]")));
    await page.keyboard.type("T-008");
    assert(await page.isDisabled("#missing"));
    assert(await page.isDisabled("#export")&&await page.isDisabled("#copy")&&await page.isDisabled("#save"));
    await calc();await check("due","330.00");
    await page.fill("#advance","1020.25");await calc();await check("refund","190.25");
    assert(await page.isHidden("#due"));
    await page.selectOption("#rows tr:nth-child(2) select","personal");
    await calc();await check("due","1609.75");
    await page.click("#add");
    assert(await page.evaluate(()=>document.activeElement.name==="date"));
    await calc();assert(await page.evaluate(()=>document.activeElement.name==="name"));
    await page.click("#rows tr:last-child button");
    assert.equal(await page.locator("#rows tr").count(),3);
    if(locale==="zh-TW"){
     const lines="2028-02-29\t=1+1\t0.1\tpersonal\t0012\n2028-03-01\t@check\t0.20\tpersonal\tB";
     await enter(JSON.stringify({rows:lines}));await check("due","0.30");
     await page.click("#save");
     await page.waitForSelector("#status:not(.bad)");
     const draft=saved.split("\n")[2];
     assert.equal(JSON.parse(draft).rows,lines.replace("0.1\t","0.10\t"));
     await page.click("#copy");
     assert(clip.includes("'=1+1")&&clip.includes("'0012")&&clip.includes("'@check"));
     await page.click("#export");assert.equal(saved,"table-copy\ntsv\n"+clip);
     await enter(lines+"\n2028-03-01\t另一筆\t1\tcompany\tb");
     await page.waitForSelector("#status.bad");
     assert.match(await page.textContent("#status"),/重複/);await check("due","0.30");
     await enter(Array.from({length:128},(_,i)=>"2028-01-01\t餐費\t1.20\tpersonal\tR"+i).join("\n"));
     await check("due","153.60");assert(await page.isDisabled("#add"));
     await enter(draft);await check("due","0.30");
     const started=new Promise(resolve=>resolveRequest=resolve);
     gate=new Promise(resolve=>release=resolve);
     await calc();await started;
     await page.fill("#advance","1.00");gate=null;release();
     await calc();await check("refund","0.70");
     assert.equal(await page.inputValue("#advance"),"1.00");
    }
    assert.deepEqual(errors,[]);
    await page.close();console.log(engine.name(),locale,"報銷試算、欄位操作與尺寸通過");
   }
  }finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
