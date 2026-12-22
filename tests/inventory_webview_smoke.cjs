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
  assert(await page.isDisabled("#stocktake"));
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
  // 盤點獨立測試區。同時涵蓋跨頁、略過、歸零、相符及增加，核對前不得異動庫存。
  await page.fill("#search","");
  await page.selectOption("#location","");
  await wait();
  await click('[data-view="all"]');
  const paper=Array.from({length:25},(_,i)=>({name:"A4 紙",location:"文件室",unit:"包",quantity:5,lot:"lot-"+String(i+1).padStart(2,"0")}));
  const seed=cli({op:"inventory_create",revision:data().revision,items:paper.slice(0,24)});
  const stock=cli({op:"inventory_create",revision:seed.revision,items:paper.slice(24)});
  await page.fill("#search","A4 紙");
  await page.waitForFunction(()=>document.querySelector("#items").innerText.includes("lot-01"));
  await wait();await layout();
  const lots=offset=>cli({op:"inventory_query",view:"all",text:"A4 紙",offset,today:first.today,revision:data().revision});
  await click("#stocktake");await layout();
  const entry=page.locator("#countRows input");
  assert.equal(await entry.count(),8);
  if(locale==="zh-TW"){
   await page.setViewportSize({width:796,height:478});
   const visible=()=>page.evaluate(()=>{
    const container=document.querySelector(".countScroll");
    const rows=document.querySelectorAll("#countRows tr");
    const header=container.querySelector("thead th");
    const top=header.getBoundingClientRect().top;
    const fourth=rows[3].getBoundingClientRect().bottom;
    const bottom=container.getBoundingClientRect().bottom;
    container.scrollTop=container.scrollHeight;
    const pinned=Math.abs(header.getBoundingClientRect().top-top)<=1;
    const end=rows[7].getBoundingClientRect().bottom;
    container.scrollTop=0;
    return {fourth,bottom,pinned,end};
   });
   const {fourth,bottom,pinned,end}=await visible();
   assert(fourth<=bottom+1 && end<=bottom+1 && pinned,JSON.stringify({fourth,bottom,pinned,end}));
   await page.setViewportSize({width,height:650});
  }
  assert(await entry.first().evaluate(el=>document.activeElement===el));
  assert.equal(await page.locator("#countRows th[scope=row]").count(),8);
  await click("#countReview");
  assert(await page.innerText("#counting [role=alert]"));
  for(const bad of ["-1","1.3","1000001"]){
   await entry.first().fill(bad);await click("#countNext");
   assert(await entry.first().evaluate(el=>el.matches(":invalid")&&document.activeElement===el));
  }
  const paste=async(i,text)=>entry.nth(i).evaluate((field,text)=>{
    const event=new Event("paste",{bubbles:true,cancelable:true});
    Object.defineProperty(event,"clipboardData",{value:{getData:type=>type==="text/plain"?text:""}});
    field.dispatchEvent(event);
    return event.defaultPrevented;
  },text);
  await entry.first().fill("3");
  for(const invalid of ["0\n-1","0\n=2","0\n12.1","0\t2","0\n1000001","4\n".repeat(9)]){
   assert(await paste(0,invalid));
   assert.equal(await entry.first().inputValue(),"3");
   assert(await page.innerText("#counting [role=alert]"));
  }
  assert(await paste(0,"0\r\n\r\n5\r\n"));
  assert.equal(await page.textContent("#counting [role=alert]"),"");
  assert.equal(await entry.nth(2).inputValue(),"5");
  assert(await paste(7,"9\n2"));
  assert.equal(await entry.last().inputValue(),"");
  await entry.first().fill("0");
  await click("#countNext");await entry.first().fill("6");await click("#countPrev");
  assert.equal(await entry.first().inputValue(),"0");assert.equal(await entry.nth(2).inputValue(),"5");
  assert.equal(await entry.nth(1).inputValue(),"");
  await click("#countReview");await layout();
  const deltas=()=>page.locator("#countRows tr td:last-child").allTextContents();
  assert.deepEqual(await deltas(),["-5","0","+1"]);
  assert.equal(data().revision,stock.revision);
  await click("#countEdit");await entry.first().fill("5");await click("#countNext");
  assert.equal(await entry.first().inputValue(),"6");await entry.first().fill("5");
  await click("#countReview");
  assert(await page.isDisabled("#countApply"));
  await click("#countEdit");await entry.first().fill("16");
  await click("#countPrev");await entry.first().fill("0");
  await click("#countReview");await layout();
  if(process.env.INVENTORY_SHOTS)await page.screenshot({path:path.join(process.env.INVENTORY_SHOTS,browser.browserType().name()+"-stock-"+locale+".png")});
  await click("#countApply");
  assert.equal(lots(0).items.find(i=>i.id===seed.created[1]).quantity,5);
  assert.equal(lots(0).items.find(i=>i.id===seed.created[8]).quantity,16);
  assert.equal(lots(24).items[0].quantity,0);
  // 由最後一頁開始，確認向前翻頁後輸入仍保留。
  await click("#stocktake");
  assert.equal(await entry.count(),1);await entry.first().fill("1");
  await click("#countPrev");assert.equal(await entry.count(),8);
  await click("#countNext");assert.equal(await entry.first().inputValue(),"1");
  await click("#countReview");
  const external=cli({op:"inventory_update",revision:data().revision,id:seed.created[2],item:{quantity:2}});
  await click("#countApply");
  assert(await page.isDisabled("#countApply"));assert(await page.innerText("#counting [role=alert]"));
  assert.equal(data().revision,external.revision);assert.equal(lots(24).items[0].quantity,0);
  await click("#counting [data-close]");await wait();
  await click("#refresh");await click("#stocktake");
  for(let i=0;i<3;i++){
   if(i===2){
    await entry.last().fill("6");
    await paste(0,"7\n7\n7\n7\n7\n7\n7\n");
    assert.equal(await entry.last().inputValue(),"6");
   }else await paste(0,"7\n".repeat(8));
   await click("#countNext");
  }
  assert(await entry.first().evaluate(el=>el.readOnly));
  await paste(0,"9\r\n");
  assert.equal(await entry.first().inputValue(),"");
  await click("#countReview");assert.equal((await deltas()).length,24);
  await page.keyboard.press("Escape");await page.waitForSelector("#counting",{state:"hidden"});
  assert.equal(data().revision,external.revision);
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
  console.log(engine+" 庫存四語系、窄視窗、領用預覽、跨頁盤點、整欄貼上、空白和歸零、版本衝突與取消通過");
 }
})().catch(e=>{console.error(e);process.exitCode=1});
