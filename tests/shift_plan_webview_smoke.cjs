// 測試實際套件與 Rust 報表，僅替換 WebView 傳輸和剪貼簿。
"use strict";
const {chromium,webkit}=require("playwright");
const {execFileSync}=require("node:child_process");
const assert=require("node:assert/strict");
const [bin="target/debug/agenticos",dir]=process.argv.slice(2);
const run=(args,input)=>execFileSync(bin,args,{input,encoding:"utf8",maxBuffer:32<<20});
const id="office.shift-plan";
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
    const count=async n=>page.waitForFunction(n=>!document.querySelector("#report").hidden&&document.querySelectorAll("#segments tr").length===n,n);
    await count(5);
    const metrics=async values=>assert.deepEqual(await page.locator("dd").allTextContents(),values);
    await metrics(["14:00","2:00","2:00","1:00"]);
    const title={"zh-TW":"團隊排班表","en-US":"Shift Planner","ja-JP":"シフト管理","ko-KR":"근무표"};
    assert.equal(await page.title(),title[locale]);
    assert.equal(await page.locator("#timeline span").count(),5);
    assert.equal(await page.locator("#timeline .clash").count(),1);
    if(dir&&locale==="zh-TW")await page.screenshot({path:dir+"/"+engine.name()+".png",fullPage:true});
    for(const width of [320,390,768,960]){
     await page.setViewportSize({width,height:770});
     assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth&&
      [...document.querySelectorAll("table")].every(t=>t.scrollWidth<=t.parentElement.clientWidth+1)),
      engine.name()+" "+locale+" "+width);
     if(dir&&locale==="zh-TW"&&width===390)await page.screenshot({path:dir+"/"+engine.name()+"-mobile.png",fullPage:true});
    }
    assert.match(await page.textContent("#jump"),/\(2\)/);
    await page.click("#jump");await count(2);
    assert(await page.isChecked("#only"));
    await page.click("#copy");
    const original=JSON.parse(clip);
    assert.equal(original.rows.split("\n").length,5);
    await page.click("#save");assert.equal(saved,"table-copy\njson\n"+clip);
    await page.click("#export");assert.equal(saved.split("\n").length,5);
    assert(saved.includes("2028-03-01 01:00 – 2028-03-01 02:00\t"+original.rows.split("\t")[0]+"\t1\t1\t1, 3"));
    await page.locator("#segments button").last().click();
    assert(await page.locator("#roster input").first().evaluate(e=>document.activeElement===e));
    await page.locator("#segments button").first().click();
    assert(await page.isHidden("#report")&&await page.isDisabled("#copy"));
    const inputs=page.locator("#roster tr:last-child input");
    assert.deepEqual(await inputs.evaluateAll(a=>a.map(e=>e.value)),["","2028-03-01T00:00","2028-03-01T01:00"]);
    assert(await inputs.first().evaluate(e=>document.activeElement===e));
    await inputs.first().fill("嘉玲");await page.click("#run");await count(1);
    await metrics(["15:00","1:00","1:00","1:00"]);
    await inputs.last().fill("2028-03-01T02:00");
    await page.locator("#roster tr:first-child input").last().fill("2028-03-01T01:00");
    await page.click("#run");await count(0);await metrics(["16:00","0:00","0:00","0:00"]);
    assert(await page.isVisible("#empty")&&await page.isDisabled("#export"));
    const paste=async text=>{
     if(!await page.isVisible("#paste"))await page.click("#importTitle");
     await page.fill("#paste",text);
     await page.click("#load");
    };
    await paste("bad\tdate\ttime");
    await page.waitForSelector("#status.bad");
    assert.equal(await inputs.first().inputValue(),"嘉玲");
    await page.uncheck("#only");
    await paste(JSON.stringify(original));await page.waitForSelector("#paste",{state:"hidden"});await count(5);
    assert.equal(await page.locator("#roster tr").count(),5);
    if(locale==="zh-TW"){
     const t=i=>"2028-03-01T"+String(Math.floor(i/60)).padStart(2,"0")+":"+String(i%60).padStart(2,"0");
     const rows=Array.from({length:128},(_,i)=>"=A1<img src=x>\t"+t(i)+"\t"+t(300-i)).join("\n");
     await paste(rows);await count(257);
     assert(await page.isDisabled("#add"));
     assert.equal(await page.locator("img").count(),0);
     await page.click("#export");assert.equal(saved.split("\n").length,260);
     assert(saved.includes("\t'=A1<img src=x>\t1\t1\t"));
     const longNames=rows.split("\n").map((line,i)=>line.replace("=A1<img src=x>","=長班".repeat(14)+i));
     await paste(longNames.join("\n"));await page.waitForSelector("#paste",{state:"hidden"});
     await page.click("#export");
     assert(saved.startsWith("table-copy\ntsv\n時段\t當班行號"));
     assert(Buffer.byteLength(saved)<512*1024);
     assert(saved.includes("\t128\t'=長班")&&saved.includes("長班127"));
     await page.locator("#roster tr:last-child button").click();
     assert(await page.isEnabled("#add"));
     await paste(JSON.stringify(original));await count(5);
     gate=new Promise(resolve=>release=resolve);
     const requested=new Promise(resolve=>resolveRequest=resolve);
     await page.click("#run");await requested;
     await page.fill("#minimum","3");release();gate=null;
     await page.waitForTimeout(100);
     assert(await page.isHidden("#report")&&await page.isDisabled("#save"));
     await page.click("#run");await count(5);
     await metrics(["14:00","8:00","10:00","1:00"]);
    }
    assert.deepEqual(errors,[]);
    await page.close();
   }
   console.log(engine.name(),"四語、窄視窗、補班、重疊定位、JSON 往返、TSV、257 時段及過期回覆通過");
  }finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
