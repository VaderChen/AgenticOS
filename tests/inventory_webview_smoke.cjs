// 以封裝後的介面和實際庫存服務驗證操作，只模擬 WebView 訊息和剪貼簿。
"use strict";
const assert=require("node:assert/strict");
const {execFileSync}=require("node:child_process");
const fs=require("node:fs"),os=require("node:os"),path=require("node:path");
const engines=require("playwright-core");
const binary=process.argv[2]||"target/debug/agenticos";
const apps=JSON.parse(execFileSync(binary,["--bundled-apps-json"],{maxBuffer:64*1024*1024}));
const app=JSON.parse(apps.find(a=>a.id==="office.inventory").package);
async function check(browser,locale,width){
 const root=fs.mkdtempSync(path.join(os.tmpdir(),"aos-inventory-"));
 const env={...process.env,HOME:root,XDG_DATA_HOME:root};
 const cli=fields=>JSON.parse(execFileSync(binary,["--inventory-ui"],{env,input:JSON.stringify(fields)}));
 const page=await browser.newPage({locale,viewport:{width,height:650}});
 try{
  const commands=[],errors=[];
  page.setDefaultTimeout(5000);
  page.on("pageerror",e=>errors.push(e.message));
  await page.route("**/*",route=>route.fulfill(route.request().url().endsWith("app.js")?
   {body:app.view.script,contentType:"application/javascript; charset=utf-8"}:
   {body:app.view.html,contentType:"text/html; charset=utf-8",
   headers:{"Content-Security-Policy":"default-src 'none';style-src 'unsafe-inline';script-src 'self'"}}));
  await page.exposeFunction("exchange",msg=>{
    if(msg.startsWith("{"))return JSON.stringify(cli(JSON.parse(msg)));
    commands.push(msg);return "OK";
  });
  await page.addInitScript(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage:window.exchange}}}}));
  const wait=()=>page.waitForSelector("main:not([aria-busy])");
  const click=async sel=>{await page.click(sel);await wait()};
  const layout=async()=>assert.deepEqual(await page.evaluate(()=>["html","main","section","aside","dialog[open]"].filter(sel=>{
    const el=document.querySelector(sel);return el&&el.scrollWidth>el.clientWidth+1;
  })),[]);
  await page.goto("https://inventory.test/");
  await wait();assert.equal(await page.title(),app.name[locale]);
  await page.waitForSelector("#empty:visible");await layout();
  const data=()=>cli({op:"inventory_query"});
  const base={name:"=咖啡",unit:"包",location:"茶水間",quantity:2};
  await click("#add");await layout();
  for(const [id,value] of Object.entries({name:base.name,place:base.location,unit:base.unit,quantity:"4",lot:"A01"}))await page.fill("#"+id,value);
  await click("#save");
  const first=data();
  assert.equal(first.items[0].quantity,4);
  await click(".info");await page.fill("#quantity","3");await click("#save");
  assert.equal(data().items[0].quantity,3);
  const items=Array.from({length:9},(_,n)=>({...base,lot:"B0"+n,expires:first.today}));
  items.push({...base,lot:"C",expires:"2000-01-01"},{...base,name:"茶",location:""});
  cli({op:"inventory_create",revision:data().revision,items});
  await click("#refresh");await click('[data-view="expired"]');
  assert.equal(await page.locator(".pick").count(),0);
  await click('[data-view="soon"]');await click("#next");await click("#prev");
  await click("#copy");assert.ok(commands.pop().includes("'=咖啡"));
  await page.selectOption("#location",":"+base.location);await wait();
  await page.fill("#search","B03");
  await page.waitForFunction(()=>document.querySelectorAll("#items li").length===1&&document.querySelector("#items").innerText.includes("B03"));
  await click(".pick");
  await page.fill("#amount","22");await click("#preview");
  assert.ok(await page.isDisabled("#withdraw"));await layout();
  await page.fill("#amount","19");await click("#preview");await click("#more");
  assert.equal(await page.locator("#plan li").count(),2);
  await click("#back");await layout();
  if(process.env.INVENTORY_SHOTS&&locale==="en")await page.screenshot({path:path.join(process.env.INVENTORY_SHOTS,browser.browserType().name()+"-narrow.png")});
  await page.fill("#amount","1");assert.ok(await page.isDisabled("#withdraw"));
  await page.fill("#amount","19");await click("#preview");
  cli({op:"inventory_update",revision:data().revision,id:first.items[0].id,item:{quantity:4}});
  await click("#withdraw");
  assert.ok(await page.isDisabled("#withdraw"));assert.ok(await page.textContent("#picking [role=alert]"));
  await click("#picking [data-close]");await page.waitForSelector("#picking",{state:"hidden"});
  await click("#refresh");await click(".pick");
  await page.fill("#amount","19");await click("#preview");await click("#withdraw");
  assert.equal(data().counts.empty,9);assert.equal(data().items.find(i=>i.lot==="A01").quantity,3);
  await click('[data-view="empty"]');await click(".info");await click("#remove");
  await click("#deleting [data-close]");assert.equal(data().counts.empty,9);
  await click("#remove");await click("#confirmDelete");assert.equal(data().counts.empty,8);
  await page.evaluate(()=>window.dispatchEvent(new Event("agenticos-editor-close")));
  await page.waitForFunction(()=>!document.querySelector("dialog[open]"));
  assert.equal(commands.at(-1),"close");assert.deepEqual(errors,[]);
 }finally{await page.close();fs.rmSync(root,{recursive:true,force:true});}
}
(async()=>{
 for(const engine of ["chromium","webkit"]){
  const browser=await engines[engine].launch({executablePath:process.env[engine.toUpperCase()+"_PATH"]});
  try{
   for(const [locale,width] of [["zh-TW",960],["en",360],["ja",620],["ko",340]])await check(browser,locale,width);
  }finally{await browser.close();}
  console.log(engine+" 庫存四語系、窄視窗、領用預覽、篩選、版本衝突和取消刪除通過");
 }
})().catch(e=>{console.error(e);process.exitCode=1});
