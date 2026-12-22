"use strict";
// 從正式套件取介面，使用隔離帳號的 CLI 處理請求。
const assert=require("node:assert/strict"),fs=require("node:fs"),os=require("node:os"),path=require("node:path");
const pw=require("playwright-core"),exec=require("node:child_process").execFileSync;
const bin=process.argv[2]||"target/debug/agenticos";
const catalog=JSON.parse(exec(bin,["--bundled-apps-json"],{maxBuffer:64*1024*1024}));
const app=JSON.parse(catalog.find(a=>a.id==="office.packing").package);
async function check(browser,engine,locale,width){
 const root=fs.mkdtempSync(path.join(os.tmpdir(),"packing-"));
 const env={...process.env,HOME:root,XDG_DATA_HOME:root};
 const cli=(op,params={})=>JSON.parse(exec(bin,["--packing-ui"],{env,input:JSON.stringify({op:"packing_"+op,...params})}));
 const compact=width===796;
 const page=await browser.newPage({locale,viewport:{width,height:compact?478:650},hasTouch:width<670});
 const errors=[],clips=[];
 page.on("pageerror",e=>errors.push(e.message));page.setDefaultTimeout(25000);
 const wait=()=>page.waitForSelector("main:not([aria-busy])");
 const click=async selector=>{await page.click(selector);await wait()};
 const shot=async tag=>{
  if(process.env.PACKING_SHOTS)await page.screenshot({path:path.join(process.env.PACKING_SHOTS,[engine,locale,tag].join("-")+".png")});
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
   return JSON.stringify(cli(op.slice(8),params));
  });
  await page.addInitScript(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage:window.exchange}}}}));
  await page.goto("https://packing.test/");await wait();
  assert.equal(await page.title(),app.name[locale]);
  await page.waitForSelector("#first:visible");await layout();
  await click("#first");await page.fill("#name","花蓮週末小旅行");await page.selectOption("#template","weekend");
  await page.fill("#date","2028-02-29");await page.fill("#carryLimit","2000");await page.fill("#checkedLimit","12000");
  await layout();await click("#save");
  const tid=cli("query").trip.id;
  assert.equal(cli("query").item_count,6);
  await click(".row:first-child input");
  assert.equal(cli("query").totals.all.packed,1);
  await click("#add");await page.fill("#name","相機鏡頭");await page.fill("#quantity","3");
  await page.fill("#grams","720");await page.fill("#note","相機包內側");await page.fill("#packed","4");
  await click("#save");assert(await page.innerText("#invalid"));assert.equal(cli("query").item_count,6);await page.fill("#packed","1");await layout();
  await click("#save");await page.waitForSelector("#carry.over");await layout();
  assert.equal(await page.locator(".row input:indeterminate").count(),1);
  assert.equal(cli("query").totals.carry.over_g,160);
  await page.evaluate(()=>window.scrollTo(0,0));await shot("main");
  await click("#copy");assert.equal(clips.length,1);assert(clips[0].includes("相機鏡頭"));
  await click("#duplicate");await page.fill("#name","下次出門");await click("#save");
  assert.equal(cli("query").totals.all.packed,0);
  assert.equal(cli("query").item_count,7);
  await page.selectOption("#trips",tid);await wait();
  assert.equal(await page.locator("#progress").evaluate(e=>e.value),2);
  await click("[data-view=pending]");assert.equal(await page.locator(".row").count(),6);
  await page.selectOption("#filter","carry");await wait();
  assert.equal(await page.locator(".row").count(),3);
  await page.keyboard.press("Control+f");assert.equal(await page.evaluate(()=>document.activeElement.id),"query");
  await page.fill("#query","內側");await page.keyboard.press("Enter");await wait();
  assert.equal(await page.locator(".row").count(),1);await click(".row button");await layout();await shot("editor");
  await click("#remove");assert.equal(await page.evaluate(()=>document.activeElement.id),"keep");
  await page.keyboard.press("Enter");await page.waitForSelector("#confirm",{state:"hidden"});
  await page.selectOption("#bag","checked");await click("#save");assert.equal(cli("query",{trip_id:tid}).totals.carry.over_g,0);
  await page.keyboard.press("Control+n");await page.fill("#name","薄外套");await click("#save");
  assert.equal(await page.locator(".row").count(),1);
  await page.locator(".row input").focus();await page.keyboard.press("Space");await wait();
  assert.equal(await page.evaluate(()=>document.activeElement.type),"checkbox");
  await click("[data-view=pending]");await click("[data-view=all]");await click("#next");
  await click(".row button");await click("#remove");await click("#delete");assert.equal(await page.locator(".row").count(),7);
  await click("#editTrip");await page.fill("#name","旅行");await click("#save");await click("#refresh");
  await click(".row button");await page.fill("#name","X".repeat(120));await page.fill("#note","Y".repeat(240));await click("#save");
  await layout();await click(".row:first-child button");await page.fill("#name","不要覆寫");
  cli("add",{revision:cli("query").revision,trip_id:tid,items:[{name:"同時加入"}]});
  await click("#save");assert(await page.innerText("#invalid"));assert(await page.locator("#save").isDisabled());
  await click("#cancel");await click("#refresh");
  assert.equal(cli("query",{trip_id:tid,text:"不要覆寫"}).total,0);
  await click("#editTrip");await click("#remove");await click("#delete");
  assert.equal(cli("query").trips.length,1);
  await page.reload();await wait();await layout();
  await click("#editTrip");await click("#remove");await click("#delete");
  await page.waitForSelector("#first:visible");
  await click("#newTrip");await page.fill("#name","臨時旅程");await click("#save");
  assert.equal(cli("query").item_count,0);await click("#add");await page.fill("#name","=A1");
  await page.fill("#note","+備註");await click("#save");await click("#copy");
  assert(clips.at(-1).includes("'=A1") && clips.at(-1).includes("'+備註"));
  await click("#editTrip");await page.keyboard.press("Escape");await page.waitForSelector("#editor",{state:"hidden"});
  await layout();assert.deepEqual(errors,[]);
  console.log(engine,locale,width,"建立、部分裝箱、篩選、限重、複製、鍵盤、分頁、編輯、刪除確認、衝突與長字排版通過");
 }finally{await page.close();fs.rmSync(root,{recursive:true,force:true})}
}
(async()=>{
 for(const [engine,cases] of [["webkit",[["zh-TW",796],["ja",375]]],["chromium",[["en",960],["ko",320]]]]){
  const browser=await pw[engine].launch(engine==="webkit"?{executablePath:process.env.GAMES_WEBKIT_BIN}:{});
  try{for(const [locale,width] of cases)await check(browser,engine,locale,width)}
  finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
