// 測試套件中的桌面應用程式。選檔與剪貼簿使用記憶體，其餘請求由本機服務執行。
"use strict";
const pw=require("playwright-core"),cp=require("node:child_process"),assert=require("node:assert/strict");
const [bin="target/debug/agenticos",folder]=process.argv.slice(2);
const apps=JSON.parse(cp.execFileSync(bin,["--bundled-apps-json"],{encoding:"utf8",maxBuffer:64<<20}));
const {view}=JSON.parse(apps.find(a=>a.id==="office.table-stack").package);
(async()=>{
 for(const engine of ["webkit","chromium"]){
  const browser=await pw[engine].launch(engine==="webkit"?{executablePath:process.env.WEBKIT_BIN}:{});
  try{
   for(const locale of ["zh-TW","en-US","ja-JP","ko-KR"]){
    const p=await browser.newPage({locale,viewport:{width:1000,height:675}});
    p.setDefaultTimeout(7500);
    const errors=[];let clip="",saved="",file="C";
    p.on("pageerror",e=>errors.push(e.message));
    await p.exposeFunction("rpc",async msg=>{
     if(msg.startsWith("clip\n")){clip=msg.slice(5);return "OK";}
     if(msg.startsWith("table-copy\n")){saved=msg.slice(11);return "S\tresult.csv";}
     if(msg==="table-open")return file;
     assert(msg.startsWith("analysis\n"));
     return cp.execFileSync(bin,["--local-tool","--analysis-request","--allow","table_stack"],{input:msg.slice(9),encoding:"utf8"});
    });
    await p.addInitScript(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage:window.rpc}}}}));
    await p.route("**/*",r=>r.fulfill(r.request().url().endsWith("app.js")?
     {body:view.script,contentType:"text/javascript"}:{body:view.html,contentType:"text/html;charset=utf-8"}));
    await p.goto("https://office.table-stack/");
    await p.addStyleTag({path:__dirname+"/../linux/webview/controls.css"});
    const ready=n=>p.waitForFunction(count=>document.querySelectorAll("#rows tr").length===count&&!document.getElementById("copy").disabled,n);
    const shot=async name=>{if(folder&&locale==="zh-TW")await p.screenshot({path:folder+"/"+engine+"-"+name+".png",fullPage:true})};
    const layout=async()=>assert.ok(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth+1 &&
        [...document.querySelectorAll("button:not([hidden])")].every(e=>e.scrollWidth<=e.clientWidth+2)),locale+" 溢位");
    await ready(9);await layout();await shot("initial");
    await p.setViewportSize({width:1002,height:478});
    await p.waitForTimeout(70);await layout();await shot("short");
    assert.ok(await p.evaluate(()=>document.getElementById("save").getBoundingClientRect().bottom<=innerHeight),locale+" 低視窗另存按鈕");
    await p.setViewportSize({width:1000,height:675});
    assert.equal(await p.innerText("#duplicates"),"1");
    assert.equal(await p.locator("#rows .missing").count(),3);
    await p.click("#matrix");await ready(3);
    assert.equal(await p.locator("#rows .missing").count(),1);
    await shot("columns");
    await p.click("#matrix");await ready(9);
    await p.locator("#dedup").focus();await p.keyboard.press("Space");await ready(8);
    assert.equal(await p.innerText("#filled"),"2");
    await p.selectOption("#mode","common");await ready(8);
    assert.equal(await p.locator("#fields th").count(),5);
    assert.equal(await p.innerText("#filled"),"0");
    await p.click("#matrix");await ready(3);
    assert.equal(await p.locator("#rows .missing").count(),1);
    await p.click("#matrix");await ready(8);
    await p.selectOption("#mode","strict");await p.waitForSelector("#status.err");
    assert(await p.locator("#save").isDisabled());
    await p.selectOption("#mode","union");await ready(8);
    await p.click("#down");await ready(8);
    assert.equal(await p.locator("#rows tr:first-child td").first().innerText(),({"zh-TW":"信封","ja-JP":"封筒","ko-KR":"봉투"})[locale]||"Envelope");
    await p.click("#up");await ready(8);
    await p.setViewportSize({width:356,height:640});await layout();await shot("narrow");
    await p.click("#edit");await p.waitForSelector("dialog[open]");await layout();
    await p.keyboard.press("Escape");await p.waitForSelector("dialog",{state:"hidden"});
    await p.setViewportSize({width:960,height:650});
    await p.click("#reset");await p.waitForSelector("#note");
    await p.click("#open");await p.waitForSelector("#open:enabled");
    assert.equal(await p.locator("#sources li").count(),0);
    file="D\t原表.csv\nID,Name\n"+Array.from({length:108},(_,i)=>String(i+1).padStart(3,"0")+",V"+i).join("\n");
    await p.click("#open");await p.waitForSelector("dialog[open]");
    assert.equal(await p.inputValue("#name"),"原表.csv");
    await p.click("#apply");await p.waitForSelector("#add:enabled");
    await p.click("#add");await p.fill("#name","原表.csv");await p.fill("#data","Name,ID\n=3+4,109\n<script>,110");
    await p.click("#apply");assert(await p.innerText("#error"));
    await p.fill("#name","補充");await p.locator("#data").press("Control+Enter");await ready(20);
    assert.equal(await p.innerText("#kept"),"110");
    await p.click("#next");await p.waitForFunction(()=>document.getElementById("range").innerText.startsWith("21"));
    await p.click("#prev");await p.waitForFunction(()=>document.getElementById("range").innerText.startsWith("1–"));
    await p.click("#copy");await p.waitForSelector("#copy:enabled");
    assert.equal(clip.split("\n").length,111);assert(clip.endsWith("補充\t109\t'=3+4\n補充\t110\t<script>"),clip.slice(-60));
    await p.click("#protect");await p.click("#save");await p.waitForSelector("#save:enabled");
    assert(saved.startsWith("csv\n")&&saved.endsWith("109,=3+4\n補充,110,<script>"));
    assert.equal(saved.split("\n").length,112);
    await p.click("#remove");await p.waitForSelector("#note");assert(await p.locator("#copy").isDisabled());
    await p.click("#reset");await p.waitForSelector("#confirm[open]");await p.keyboard.press("Escape");
    assert.equal(await p.locator("#sources li").count(),1);
    await p.click("#reset");await p.click("#accept");await p.waitForSelector("#sources li",{state:"detached"});
    assert.deepEqual(errors,[]);
    console.log(engine,locale,"欄位、缺漏、去重、排序、鍵盤、窄視窗、開檔、跨頁與另存通過");
    await p.close();
   }
  }finally{await browser.close();}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
