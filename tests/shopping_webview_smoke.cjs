"use strict";
// 從正式套件取介面，使用隔離帳號的 CLI 處理請求。
const assert=require("node:assert/strict"),fs=require("node:fs"),os=require("node:os"),path=require("node:path");
const pw=require("playwright-core"),exec=require("node:child_process").execFileSync;
const bin=process.argv[2]||"target/debug/agenticos";
const catalog=JSON.parse(exec(bin,["--bundled-apps-json"],{maxBuffer:64*1024*1024}));
const app=JSON.parse(catalog.find(a=>a.id==="office.shopping").package);
const scaler=JSON.parse(catalog.find(a=>a.id==="utilities.recipe").package);
// 在同一語系開食譜應用程式，實際計算需買的包數、金額與分數，讀取複製結果。
async function recipe(browser,locale){
 const page=await browser.newPage({locale});
 try{
  await page.route("**/*",r=>r.fulfill(r.request().url().endsWith("/app.js")?
    {body:scaler.view.script,contentType:"application/javascript;charset=utf-8"}:
    {body:scaler.view.html,contentType:"text/html;charset=utf-8"}));
  await page.addInitScript(()=>Object.defineProperty(navigator,"clipboard",{value:{writeText:async text=>{window.copied=text}}}));
  await page.goto("https://recipe.test/");
  await page.click("#clear");await page.check("#stock");await page.fill("#to","2");
  await page.click("summary");
  await page.fill("#paste","雞蛋\t10\t顆\t2\t6\t58\n鮮奶\t1 1/2\t杯\n番茄\t300\tg\t0\t300\t65");
  await page.click("#append");await page.click("#shopping");
  const copy=await page.evaluate(()=>window.copied);
  assert(copy.includes("雞蛋\t8\t顆\t6\t2\t58\t116.00"));
  return copy;
 }finally{await page.close()}
}
async function check(browser,engine,locale,width){
 const copied=await recipe(browser,locale);
 const root=fs.mkdtempSync(path.join(os.tmpdir(),"shopping-"));
 const env={...process.env,HOME:root,XDG_DATA_HOME:root};
 const cli=(op,params={})=>JSON.parse(exec(bin,["--shopping-ui"],{env,input:JSON.stringify({op:"shopping_"+op,...params})}));
 const compact=width===796;
 const page=await browser.newPage({locale,viewport:{width,height:compact?478:650},hasTouch:width<670,colorScheme:locale==="ja"?"dark":"light"});
 const errors=[],clips=[];
 page.on("pageerror",e=>errors.push(e.message));page.setDefaultTimeout(25000);
 const wait=()=>page.waitForSelector("main:not([aria-busy])");
 const click=async selector=>{await page.click(selector);await wait()};
 const shot=async tag=>{
  if(process.env.SHOPPING_SHOTS)await page.screenshot({path:path.join(process.env.SHOPPING_SHOTS,[engine,locale,tag].join("-")+".png")});
 };
 const layout=async()=>assert.deepEqual(await page.evaluate(()=>["html","main","section","dialog[open]","#items","aside","#views",".row",".filters"].filter(s=>{
  const e=document.querySelector(s);return e&&e.scrollWidth>e.clientWidth+1;
 })),[]);
 try{
  await page.route("**/*",route=>route.fulfill(route.request().url().endsWith("/app.js")?
   {body:app.view.script,contentType:"application/javascript;charset=utf-8"}:
   {body:app.view.html,contentType:"text/html;charset=utf-8",headers:{"Content-Security-Policy":"default-src 'none';style-src 'unsafe-inline';script-src 'self'"}}));
  await page.exposeFunction("exchange",msg=>{
   if(msg.startsWith("clip\n")){clips.push(msg);return "OK"}
   const {op,...params}=JSON.parse(msg);
   return JSON.stringify(cli(op.slice("shopping_".length),params));
  });
  await page.addInitScript(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage:window.exchange}}}}));
  await page.goto("https://shopping.test/");await wait();
  assert.equal(await page.title(),app.name[locale]);
  await page.waitForSelector("#first:visible");await layout();
  await click("#first");await page.fill("#name","週末採買");await page.fill("#budget","200");
  await layout();await click("#save");
  const lid=cli("query").list.id;
  await click("#paste");await page.fill("#source","咖啡\n數量錯誤\t-2");await click("#save");
  assert(await page.innerText("#invalid"));assert.equal(cli("query").item_count,0);
  // 無包裝、無價格、跨語系及整批失敗都不能改寫原清單。
  for(const [input,expect] of [
   ["名稱\t需採買\t單位\n牛奶\t1 1/2\t杯","1 1/2 杯"],
   ["Name\tTo buy\tUnit\tPack size\tPacks to buy\nFlour\t1500\tg\t500\t3","Flour × 3"],
  ]){
   await page.fill("#source",input);assert((await page.innerText("#preview")).includes(expect));
  }
  for(const input of ["名稱\t需採買\t單位\n牛奶\t1/0\t杯","米\n".repeat(25),("米".repeat(40)+"\n").repeat(24)]){
   await page.fill("#source",input);assert(await page.innerText("#invalid"));
   assert.equal(await page.locator("#preview div").count(),0);
  }
  assert.equal(cli("query").item_count,0);
  await page.fill("#source",copied);
  assert.equal(await page.locator("#preview div").count(),3);await layout();await shot("paste");await click("#save");
  const initial=cli("query");assert.equal(initial.item_count,3);
  assert.equal(initial.items[0].quantity,2);assert.equal(initial.items[0].unit,"6 顆");
  assert.equal(initial.items[1].unit,"1 1/2 杯");assert.equal(initial.items[1].quantity,1);
  assert.equal(initial.totals.projected.total,null);assert.equal(initial.totals.projected.subtotal,"181.00");
  assert.equal(initial.totals.balance,null);
  if(width<670){await page.locator(".row:first-child .tick").tap();await wait()}
  else await click(".row:first-child input");
  assert.equal(cli("query").totals.spent.unknown,2);
  await click("[data-view=unpriced]");assert.equal(await page.locator(".row").count(),2);
  await click(".row:first-child button");await page.fill("#bought","3");await click("#save");
  assert(await page.innerText("#invalid"));await page.fill("#bought","1");
  await page.fill("#paid","80.355");await click("#save");assert(await page.innerText("#invalid"));
  await page.fill("#paid","80.35");await layout();await click("#save");
  await page.waitForSelector("#balance.over");await layout();
  if(compact)assert(await page.evaluate(()=>{
   const box=document.querySelector("#balance").getBoundingClientRect();
   return box.top>0&&box.bottom<=innerHeight;
  }),"短視窗不需捲動便可見超支提醒");
  assert.equal(await page.locator(".row input:indeterminate").count(),1);
  assert.equal(cli("query").totals.over_by,"3.35");
  await click("#add");await page.fill("#name","全麥吐司");await page.fill("#quantity","2");
  await page.fill("#unit","袋");await page.fill("#price","30.50");await page.fill("#note","切厚片");
  await click("#save");assert.equal(cli("query").totals.projected.subtotal,"264.35");
  await page.evaluate(()=>window.scrollTo(0,0));await shot("main");
  await click("#copy");assert.equal(clips.length,1);assert(clips[0].includes("全麥吐司"));
  await click("#duplicate");await page.fill("#name","下週採買");await click("#save");
  assert.equal(cli("query").totals.bought,0);assert.equal(cli("query").item_count,4);
  await page.selectOption("#lists",lid);await wait();
  assert.equal(await page.locator("#progress").evaluate(n=>n.value),1);
  await page.keyboard.press("Control+f");assert.equal(await page.evaluate(()=>document.activeElement.id),"query");
  await page.fill("#query","切厚");await page.keyboard.press("Enter");await wait();
  assert.equal(await page.locator(".row").count(),1);
  await page.locator(".row input").focus();await page.keyboard.press("Space");await wait();
  assert.equal(await page.evaluate(()=>document.activeElement.type),"checkbox");
  await click("[data-view=bought]");assert.equal(await page.locator(".row").count(),1);
  await page.fill("#query","");await wait();await click("[data-view=all]");
  await click("#paste");await page.fill("#source","咖啡\t2\t袋\t5.50\t淺焙\n花生\n麵粉\n紅豆");
  await click("#save");await click("#next");
  await click(".row button");await click("#remove");await click("#keep");await click("#remove");await click("#delete");
  assert.equal(await page.locator(".row").count(),7);
  await click("#editList");await page.fill("#name","超市");await click("#save");await click("#refresh");
  await click(".row button");await page.fill("#name","X".repeat(120));await page.fill("#note","Y".repeat(240));await click("#save");
  await layout();await click(".row:first-child button");await page.fill("#name","不要覆寫");
  cli("add",{revision:cli("query").revision,list_id:lid,items:[{name:"同時加入"}]});
  await click("#save");assert(await page.innerText("#invalid"));assert(await page.locator("#save").isDisabled());
  await click("#cancel");await click("#refresh");await page.selectOption("#lists",lid);await wait();
  assert.equal(cli("query",{list_id:lid,text:"不要覆寫"}).total,0);
  await click("#editList");await click("#remove");await click("#delete");
  assert.equal(cli("query").lists.length,1);
  await page.reload();await wait();await layout();
  await click("#editList");await click("#remove");await click("#delete");
  await page.waitForSelector("#first:visible");
  await click("#newList");await page.fill("#name","採買");await click("#save");
  assert.equal(cli("query").item_count,0);await click("#add");await page.fill("#name","=A1");
  await page.fill("#note","+備註");await click("#save");await click("#copy");
  assert(clips.at(-1).includes("'=A1") && clips.at(-1).includes("'+備註"));
  await click("#editList");await page.keyboard.press("Escape");await page.waitForSelector("#editor",{state:"hidden"});
  await layout();assert.deepEqual(errors,[]);
  console.log(engine,locale,width,"食譜轉入、預覽、部分採買、缺價、超支、複製、鍵盤、分頁、刪除確認、衝突和排版通過");
 }finally{await page.close();fs.rmSync(root,{recursive:true,force:true})}
}
(async()=>{
 for(const [engine,cases] of [["webkit",[["zh-TW",796],["ja",375]]],["chromium",[["en",960],["ko",320]]]]){
  const browser=await pw[engine].launch(engine==="webkit"?{executablePath:process.env.GAMES_WEBKIT_BIN}:{});
  try{for(const [locale,width] of cases)await check(browser,engine,locale,width)}
  finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
