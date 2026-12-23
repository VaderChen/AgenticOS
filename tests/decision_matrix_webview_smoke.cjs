// 測試實際套件與 Rust 報表，僅替換 WebView 傳輸和剪貼簿。
"use strict";
const {chromium,webkit}=require("playwright");
const {execFileSync}=require("node:child_process");
const assert=require("node:assert/strict");
const [bin="target/debug/agenticos",dir]=process.argv.slice(2);
const run=(args,input)=>execFileSync(bin,args,{input,encoding:"utf8",maxBuffer:32<<20});
const id="office.decision-matrix";
const entry=JSON.parse(run(["--bundled-apps-json"])).find(app=>app.id===id);
const {view}=JSON.parse(entry.package);
(async()=>{
 for(const engine of [webkit,chromium]){
  const browser=await engine.launch({executablePath:engine===webkit?process.env.WEBKIT_BIN:process.env.CHROMIUM_BIN});
  try{
   for(const locale of ["zh-TW","en-US","ja-JP","ko-KR"]){
    const page=await browser.newPage({viewport:{width:1080,height:760},locale});
    let saved="",clip="",gate,release,resolveRequest;
    const errors=[];
    page.setDefaultTimeout(10000);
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
    const count=async n=>page.waitForFunction(n=>!document.getElementById("summary").hidden&&document.querySelectorAll("#ranking button").length===n,n);
    const title={"zh-TW":"方案評比","en-US":"Decision Matrix","ja-JP":"選択肢の比較","ko-KR":"대안 평가"};
    await count(3);
    assert.equal(await page.title(),title[locale]);
    assert.equal(await page.textContent("#best"),"72.2500");
    assert.equal(await page.textContent("#leader"),await page.inputValue("#rows-1-0"));
    if(dir&&locale==="zh-TW")await page.screenshot({path:dir+"/"+engine.name()+".png",fullPage:true});
    for(const width of [320,390,768,900,1080]){
     await page.setViewportSize({width,height:760});
     assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth&&
      [...document.querySelectorAll("table")].every(t=>t.scrollWidth<=t.parentElement.clientWidth+1)),
      engine.name()+" "+locale+" "+width+" "+await page.evaluate(()=>JSON.stringify([...document.querySelectorAll("table")].map(t=>[t.scrollWidth,t.parentElement.clientWidth]))));
     if(dir&&locale==="zh-TW"&&width===390)await page.screenshot({path:dir+"/"+engine.name()+"-mobile.png",fullPage:true});
    }
    await page.locator("#ranking .rejected").click();
    assert.equal(await page.locator("#detail small.error").count(),1);
    assert.match(await page.textContent("#detail"),/≤ 21/);
    await page.click("#copy");
    const setup=JSON.parse(clip);
    await page.click("#save");assert.equal(saved,"table-copy\njson\n"+clip);
    await page.click("#export");assert.equal(saved.split("\n").length,6);
    await page.fill("#criteria-1-4","22");
    assert(await page.isHidden("#actions"));
    await page.click("#run");await count(3);
    assert.equal(await page.textContent("#best"),"80.7500");
    await page.fill("#criteria-1-3","30");
    await page.click("#run");
    assert(await page.isHidden("#summary"));
    assert.equal(await page.getAttribute("#criteria-1-3","aria-invalid"),"true");
    await page.fill("#criteria-1-3","5");
    await page.click("#addRule");
    assert.equal(await page.locator("#rows-2-4").count(),1);
    await page.locator("#criteria .remove").last().click();
    assert.equal(await page.locator("#rows-2-4").count(),0);
    await page.click("#addRow");
    await page.click("#run");
    assert(await page.isHidden("#summary"));
    await page.locator("#rows .remove").last().click();
    await page.locator("#samples button").nth(1).click();await count(3);
    await page.check("#eligible");await page.click("#run");await count(2);
    await page.click("#import");
    await page.fill("#text","broken");
    await page.click("#apply");await page.waitForSelector("#text[aria-invalid=true]");
    assert.equal(await page.locator("#ranking button").count(),2);
    await page.fill("#text",JSON.stringify(setup));await page.click("#apply");await count(3);
    assert.equal(await page.textContent("#best"),"72.2500");
    await page.locator("#samples button").nth(2).click();await count(3);
    if(locale==="zh-TW"){
     await page.click("#import");
     const rows=Array.from({length:63},(_,i)=>["=X"+i,"32","12","0"]);
     await page.fill("#text",rows.map(r=>r.join("\t")).join("\n"));
     await page.click("#apply");await count(63);
     assert.match(await page.textContent("#leader"),/63/);
     await page.click("#export");assert(saved.includes("'=X0\t"));
     assert.equal(saved.split("\n").length,66);
     const started=new Promise(r=>resolveRequest=r);gate=new Promise(r=>release=r);
     await page.click("#run");await started;
     await page.fill("#rows-0-0","<i>更新</i>");gate=null;release();
     await page.waitForFunction(()=>!document.getElementById("run").disabled);
     assert(await page.isHidden("#summary"));
     await page.click("#run");await count(63);
     assert.equal(await page.locator("#ranking i").count(),0);
     assert.match(await page.locator("#ranking .result").first().textContent(),/<i>更新<\/i>/);
    }
    assert.deepEqual(errors,[]);
    console.log(engine.name(),locale,"輸入、門檻、分頁、匯出、匯入及窄版驗證通過");
    await page.close();
   }
  }finally{await browser.close();}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
