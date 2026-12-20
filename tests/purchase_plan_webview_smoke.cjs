// 測試實際套件與 Rust 報表，僅替換 WebView 傳輸和剪貼簿。
"use strict";
const {chromium,webkit}=require("playwright");
const {execFileSync}=require("node:child_process");
const assert=require("node:assert/strict");
const [bin="target/debug/agenticos",dir]=process.argv.slice(2);
const run=(args,input)=>execFileSync(bin,args,{input,encoding:"utf8",maxBuffer:32<<20});
const id="office.purchase-plan";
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
    await page.waitForSelector("#lines tr");
    assert.equal(await page.textContent("#amount"),"320.40");
    assert.equal(await page.locator("#lines tr").count(),4);
    if(dir && locale==="zh-TW")await page.screenshot({path:dir+"/"+engine.name()+".png",fullPage:true});
    const supplier=await page.locator("#rows input").first().inputValue();
    await page.selectOption("#supplier",{value:supplier});
    await page.check("#only");
    assert.equal(await page.textContent("#amount"),"30.00");
    assert.equal(await page.locator("#lines tr").count(),1);
    await page.click("#copy");
    assert.equal(clip.split("\n")[1],supplier+"\tA4-80\t4\t24\t1.25\t30.00");
    await page.click("#export");
    assert.equal(saved,"table-copy\ntsv\n"+clip);
    for(const width of [320,390,768]){
     await page.setViewportSize({width,height:770});
     assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth &&
      [...document.querySelectorAll(".scroll")].every(c=>c.getBoundingClientRect().right<=innerWidth+1 && (innerWidth>660||c.scrollWidth<=c.clientWidth+1))),locale);
     if(width===390 && dir && locale==="zh-TW")await page.screenshot({path:dir+"/"+engine.name()+"-mobile.png",fullPage:true});
    }
    if(locale==="zh-TW"){
     await page.click("summary");
     await page.fill("#paste","錯誤\t缺少欄位");
     await page.click("#load");
     await page.waitForSelector("#status.bad");
     assert.equal(await page.locator("#rows tr").count(),4);
     const special="=A1\t0001\t5\t2\t3\t20\t6\t4\t1.25";
     await page.fill("#paste",special+"\n"+special);
     await page.click("#load");
     await page.waitForFunction(()=>document.querySelector("#status").textContent.includes("重複"));
     assert.equal(await page.locator("#rows tr").count(),4);
     await page.fill("#paste",[special,...Array.from({length:127},(_,i)=>"<img>\tB"+i+"\t0\t0\t0\t2\t2\t1\t0.01")].join("\n"));
     await page.click("#load");
     await page.waitForFunction(()=>document.querySelectorAll("#lines tr").length===128);
     assert.equal(await page.textContent("#amount"),"32.54");
     assert(await page.isDisabled("#add"));
     assert.equal(await page.locator("img").count(),0);
     await page.click("#copy");
     const text=clip.split("\n");
     assert.equal(text.length,129);
     assert.equal(text[1],"'=A1\t'0001\t4\t24\t1.25\t30.00");
     assert.equal(text.at(-1),"<img>\tB126\t1\t2\t0.01\t0.02");
     await page.locator("#rows button").first().click();
     assert(await page.isHidden("#report"));
     await page.click("#add");
     assert.equal(await page.locator("#rows tr").count(),128);
     await page.click("summary");
     await page.fill("#paste",special);
     await page.click("#load");
     await page.waitForFunction(()=>document.querySelectorAll("#lines tr").length===1);
     await page.click("#save");
     assert.equal(JSON.parse(clip).rows,special);
     await page.click("#backup");
     assert.equal(saved,"table-copy\njson\n"+clip);
     await page.click("summary");
     await page.fill("#paste",clip);await page.click("#load");
     await page.waitForSelector("#paste",{state:"hidden"});
     assert.equal(await page.locator("#rows input").nth(1).inputValue(),"0001");
     const input=page.locator("#rows input").nth(2);
     await input.fill("100");await page.click("#run");
     await page.waitForSelector("#empty");
     assert(await page.isDisabled("#copy"));
     gate=new Promise(resolve=>release=resolve);
     const requested=new Promise(resolve=>resolveRequest=resolve);
     await input.fill("1");await page.click("#run");await requested;
     await input.fill("50");release();gate=null;
     await page.click("#run");await page.waitForSelector("#empty");
     assert.equal(await page.textContent("#orders"),"0");
     const long=Array.from({length:128},(_,i)=>"甲".repeat(43)+"\t"+i+"\t0\t0\t0\t1\t1\t1\t1.25").join("\n");
     await page.click("summary");await page.fill("#paste",long);await page.click("#load");
     await page.waitForFunction(()=>document.querySelectorAll("#lines tr").length===128);
     await page.click("#copy");await page.waitForSelector("#status.bad");
     assert((await page.textContent("#status")).includes("16 KiB"));
     await page.click("#export");assert.equal(saved.split("\n").length,131);
     await page.click("#backup");assert.equal(JSON.parse(saved.split("\n")[2]).rows,long);
    }
    assert.deepEqual(errors,[]);
    await page.close();
   }
   console.log(engine.name(),"四語介面、窄視窗、篩選、跨頁複製、錯誤保留與過期回覆通過");
  }finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
