// 測試實際套件與 Rust 報表，僅替換 WebView 傳輸和剪貼簿。
"use strict";
const {chromium,webkit}=require("playwright");
const {execFileSync}=require("node:child_process");
const assert=require("node:assert/strict");
const [bin="target/debug/agenticos",dir]=process.argv.slice(2);
const run=(args,input)=>execFileSync(bin,args,{input,encoding:"utf8",maxBuffer:32<<20});
const id="office.team-plan";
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

    const state=n=>page.waitForFunction(n=>document.querySelectorAll("#teams li").length===n&&!document.querySelector("#run").disabled,n);
    const importRows=async text=>{
     if(!await page.isVisible("#paste"))await page.click("#importTitle");
     await page.fill("#paste",text);await page.click("#replace");
    };
    const replace=async(text,n)=>{
     await importRows(text);
     await page.waitForSelector("#paste",{state:"hidden"});await state(n);
    };
    const fits=async()=>assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth+1));
    await state(12);
    assert.equal(await page.locator("#teams article").count(),4);
    assert(await page.locator("#teams ul").evaluateAll(a=>a.every(e=>new Set(Array.from(e.querySelectorAll("span"),n=>n.textContent)).size===3)));
    assert(!/undefined/.test(await page.locator("body").innerText()));
    await fits();
    await page.setViewportSize({width:390,height:780});
    await fits();
    if(dir&&locale==="zh-TW"&&engine===webkit)await page.screenshot({path:dir+"/webkit390.png",fullPage:true});
    await page.setViewportSize({width:956,height:710});
    await page.locator("#roster input").first().press("Space");
    await state(12);
    assert.equal(await page.locator("#teams article").count(),5);
    const absent=await page.locator("#roster input[type=text]").first().inputValue();
    assert.equal(await page.locator("#teams article:last-child li b").innerText(),absent);
    await page.selectOption("#mode","capacity");
    assert(await page.isDisabled("#copy")&&await page.isHidden("#result"));
    await page.fill("#size","5");await page.press("#size","Enter");await state(12);
    const sizes=()=>page.locator("#teams ul").evaluateAll(a=>a.map(e=>e.childElementCount));
    assert.deepEqual(await sizes(),[4,4,3,1]);
    const seed=await page.inputValue("#seed");
    await page.click("#shuffle");await state(12);
    assert.notEqual(await page.inputValue("#seed"),seed);
    await page.click("#save");
    assert(saved.startsWith("table-copy\njson\n"));
    const draft=saved.slice(16), before=await page.locator("#teams").innerText();
    assert.equal(JSON.parse(draft).mode,"capacity");
    await importRows('{"rows":"broken","size":3}');
    await page.waitForSelector("#status.bad");
    assert.equal(await page.locator("#teams").innerText(),before);
    await replace(JSON.stringify({size:2,rows:"=1+2\tA\n001\tB\n<img>\tA\n@X\tB\n-1\t\tout"}),5);
    assert.equal(await page.locator("#teams img").count(),0);
    await page.click("#copy");
    assert(clip.includes("'=1+2")&&clip.includes("'001")&&clip.includes("'@X")&&clip.includes("'-1"));
    assert.equal(clip.split("\n").length,6);
    await page.click("#export");assert.equal(saved,"table-copy\ntsv\n"+clip);
    await page.fill("#search","<img>");
    assert.deepEqual(await sizes(),[2]);
    await page.locator("#teams button").first().click();
    assert.equal(clip.split("\n").length,3);
    assert(clip.includes("<img>"));
    await replace(draft,12);
    assert.equal(await page.locator("#teams").innerText(),before);
    await page.click("#add");assert(await page.isDisabled("#export"));
    assert(await page.locator("#roster .editor:last-child input[type=text]").first().evaluate(n=>n===document.activeElement));
    await page.click("#run");await page.waitForSelector("#status.bad");
    await page.locator(".remove").last().click();await page.click("#run");await state(12);
    if(locale==="zh-TW"){
     const people=Array.from({length:256},(_,i)=>"第"+(i+1)+"位"+"同".repeat(40)+"\t部門"+i%12);
     await replace(JSON.stringify({mode:"capacity",size:21,seed:5,rows:people.join("\n")}),256);
     assert(await page.isDisabled("#add"));assert.equal((await sizes()).length,13);
     const last=clip;await page.click("#copy");assert.equal(clip,last);
     assert((await page.innerText("#status")).includes("16 KiB"));
     await page.click("#export");assert.equal(saved.split("\n").length,259);
     await page.fill("#search","第256位");
     assert.equal(await page.locator("#teams article").count(),1);await fits();
     let got;
     const pending=new Promise(done=>{got=done});
     gate=new Promise(done=>{release=done});resolveRequest=got;
     await page.click("#run");await pending;
     await page.fill("#seed","7");release();gate=null;
     await page.waitForTimeout(150);
     assert(await page.isDisabled("#export")&&await page.isHidden("#result"));
    }
    assert.deepEqual(errors,[]);
    console.log(engine.name(),locale,"窄窗、鍵盤、出席、容量、分組、搜尋、匯出與還原通過");
    await page.close();
   }
  }finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
