"use strict";
// 從正式套件取介面，使用隔離帳號的 CLI 處理請求。
const assert=require("node:assert/strict"),fs=require("node:fs"),os=require("node:os"),path=require("node:path");
const pw=require("playwright-core"),exec=require("node:child_process").execFileSync;
const bin=process.argv[2]||"target/debug/agenticos";
const catalog=JSON.parse(exec(bin,["--bundled-apps-json"],{maxBuffer:64*1024*1024}));
const app=JSON.parse(catalog.find(a=>a.id==="office.habits").package);
async function check(browser,engine,locale,width){
 const root=fs.mkdtempSync(path.join(os.tmpdir(),"habits-"));
 const env={...process.env,HOME:root,XDG_DATA_HOME:root};
 const cli=(op,params={})=>JSON.parse(exec(bin,["--habits-ui"],{env,input:JSON.stringify({op:"habit_"+op,...params})}));
 const page=await browser.newPage({locale,viewport:{width,height:650}});
 const errors=[],clips=[];
 page.on("pageerror",e=>errors.push(e.message));page.setDefaultTimeout(5000);
 const wait=()=>page.waitForSelector("main:not([aria-busy])");
 const click=async selector=>{await page.click(selector);await wait()};
 const shot=async tag=>{
  if(process.env.HABITS_SHOTS)await page.screenshot({path:path.join(process.env.HABITS_SHOTS,[engine,locale,tag].join("-")+".png")});
 };
 const layout=async()=>assert.deepEqual(await page.evaluate(()=>["html","main","section","dialog[open]","#panel",".row"].filter(s=>{
  const e=document.querySelector(s);return e&&e.scrollWidth>e.clientWidth+1;
 })),[]);
 try{
  await page.route("**/*",route=>route.fulfill(route.request().url().endsWith("/app.js")?
   {body:app.view.script,contentType:"application/javascript;charset=utf-8"}:
   {body:app.view.html,contentType:"text/html;charset=utf-8",headers:{"Content-Security-Policy":"default-src 'none';style-src 'unsafe-inline';script-src 'self'"}}));
  await page.exposeFunction("exchange",msg=>{
   if(msg.startsWith("clip\n")){clips.push(msg);return "OK"}
   const {op,...params}=JSON.parse(msg);
   return JSON.stringify(cli(op.slice(6),params));
  });
  await page.addInitScript(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage:window.exchange}}}}));
  await page.goto("https://habits.test/");await wait();
  assert.equal(await page.title(),app.name[locale]);
  await page.waitForSelector("#empty:visible");await layout();
  await page.keyboard.press("Control+n");await page.waitForSelector("#editor[open]");await layout();

  await page.fill("#name","=閱讀 <b>書</b>");
  const monday=cli("query").week;
  await page.fill("#since",monday);
  await page.check("#daybook");
  await page.locator("#days input").first().focus();
  await page.keyboard.press("Space");
  assert.equal(await page.locator("#days input:checked").count(),6);
  await page.keyboard.press("Space");
  await click("#save");
  await page.waitForSelector("#items .row");
  assert.equal(await page.locator("#items .label strong").textContent(),"=閱讀 <b>書</b>");
  assert.equal(await page.locator("#items b").count(),0);
  assert(cli("query").items[0].daybook);
  await click("#items .current .tick");
  assert.equal(cli("query").counts.done,1);
  assert.equal(await page.locator("#items .done").count(),1);
  await page.keyboard.press("Space");await wait();
  assert.equal(cli("query").counts.done,0);
  await click("#items .current .tick");
  await click("#copy");assert.equal(clips.length,1);assert(clips[0].includes("'=閱讀"));
  await click("#earlier");assert.equal(await page.locator(".tick").count(),0);
  await click("#now");assert.equal(await page.locator(".tick.done").count(),1);
  await click("#later");assert.equal(await page.locator(".tick").count(),0);
  await click("#now");
  await click("#items .edit");await page.check("#paused");await click("#save");
  assert.equal(cli("query",{view:"paused"}).total,1);
  await click("#items .edit");await page.uncheck("#paused");await page.fill("#name","晨間閱讀");
  await click("#save");
  for(const name of ["練習吉他","寫日記","澆花","背單字","慢跑","整理桌面"]){
   cli("create",{item:{name},revision:cli("query").revision});
  }
  await click("#items .current .tick");
  await page.waitForSelector("#message:visible");
  assert.equal(cli("query").counts.done,1);
  assert(await page.isDisabled("#add"));
  await click("#refresh");await layout();await shot("weekly");
  assert.equal(await page.locator("#items .row").count(),6);
  await click("#next");assert.equal(await page.locator("#items .row").count(),1);
  await click("#prev");assert.equal(await page.locator("#items .row").count(),6);
  await page.keyboard.press("Control+f");await page.keyboard.type("XYZ");await page.keyboard.press("Enter");await wait();
  await page.waitForSelector("#empty:visible");
  await page.fill("#query","閱讀");await click("#find");
  assert.equal(await page.locator("#items .row").count(),1);
  await click("#items .edit");await layout();await shot("edit");
  for(const cb of await page.locator("#days input").all())await cb.uncheck();
  await click("#save");await page.waitForSelector("#invalid:visible");
  assert.equal(await page.locator("#days input[aria-invalid=true]").count(),1);
  await page.keyboard.press("Escape");
  await click("#items .edit");await click("#remove");await click("#back");
  assert.equal(cli("query").total,7);
  await click("#remove");await click("#erase");
  assert.equal(cli("query").total,6);
  assert.deepEqual(errors,[]);
  console.log(engine,locale,width,"鍵盤、排程、打卡與取消、複製、改期、暫停、翻週、搜尋、分頁、刪除及版本衝突通過");
 }finally{await page.close();fs.rmSync(root,{recursive:true,force:true})}
}
(async()=>{
 for(const [engine,cases] of [["webkit",[["zh-TW",1000],["ja",375]]],["chromium",[["en",720],["ko",390]]]]){
  const browser=await pw[engine].launch(engine==="webkit"?{executablePath:process.env.GAMES_WEBKIT_BIN}:{});
  try{for(const [locale,width] of cases)await check(browser,engine,locale,width)}
  finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
