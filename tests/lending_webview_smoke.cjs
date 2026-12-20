"use strict";
// 從正式套件取介面，使用隔離帳號的 CLI 處理請求。
const assert=require("node:assert/strict"),fs=require("node:fs"),os=require("node:os"),path=require("node:path");
const pw=require("playwright-core"),exec=require("node:child_process").execFileSync;
const bin=process.argv[2]||"target/debug/agenticos";
const catalog=JSON.parse(exec(bin,["--bundled-apps-json"],{maxBuffer:64*1024*1024}));
const app=JSON.parse(catalog.find(a=>a.id==="office.lending").package);
async function check(browser,engine,locale,width){
 const root=fs.mkdtempSync(path.join(os.tmpdir(),"lending-"));
 const env={...process.env,HOME:root,XDG_DATA_HOME:root};
 const cli=(op,params={})=>JSON.parse(exec(bin,["--lending-ui"],{env,input:JSON.stringify({op:"lending_"+op,...params})}));
 const page=await browser.newPage({locale,viewport:{width,height:650}});
 const errors=[],clips=[];
 page.on("pageerror",e=>errors.push(e.message));page.setDefaultTimeout(5000);
 const wait=()=>page.waitForSelector("main:not([aria-busy])");
 const click=async selector=>{await page.click(selector);await wait()};
 const shot=async tag=>{
  if(process.env.LENDING_SHOTS)await page.screenshot({path:path.join(process.env.LENDING_SHOTS,[engine,locale,tag].join("-")+".png")});
 };
 const layout=async()=>assert.deepEqual(await page.evaluate(()=>["html","main","section","dialog[open]","#tableBox"].filter(s=>{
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
  await page.goto("https://lending.test/");await wait();
  assert.equal(await page.title(),app.name[locale]);
  await page.waitForSelector("#empty:visible");await layout();
  await page.keyboard.press("Control+n");await page.waitForSelector("#editor[open]");await layout();
  await click("#save");
  assert(await page.isVisible("#editor[open]"));
  assert.equal(cli("query").total,0);
  const day=cli("query").today;
  for(const [k,v] of Object.entries({name:"=相機 <b>盒</b>",person:"小美",quantity:"4",unit:"台",due:day,note:"會議室借用"}))await page.fill("#"+k,v);
  await click("#save");await page.waitForSelector("#items tr");
  assert.equal(await page.locator("#items .link").textContent(),"=相機 <b>盒</b>");
  assert.equal(await page.locator("#items b").count(),0);
  await layout();await shot("list");
  await click("#copy");assert.equal(clips.length,1);assert(clips[0].includes("'=相機"));
  await click("#items td button");await page.fill("#amount","5");await click("#record");
  assert(await page.isVisible("#returnBox[open]"));
  await page.fill("#amount","1");await click("#record");
  assert.equal(cli("query").items[0].remaining,3);
  await click("#items .link");await layout();await shot("history");
  assert.equal(await page.locator("#log li").count(),1);
  await click("#undo");assert(await page.isVisible("#confirm[open]"));
  await click("#proceed");assert.equal(cli("query").items[0].remaining,4);
  await click("#items .link");await click("#edit");await page.fill("#due","");await click("#save");
  assert.equal(cli("query").items[0].due,null);
  await click("#items td button");await click("#record");
  assert.equal(cli("query",{view:"closed"}).total,1);
  await click("#items .link");await click("#remove");await page.keyboard.press("Escape");
  assert.equal(cli("query",{view:"closed"}).total,1);
  await click("#items .link");await click("#remove");await click("#proceed");
  assert.equal(cli("query",{view:"all"}).total,0);
  for(let n=1;n<=9;n++)cli("create",{revision:cli("query").revision,item:{name:"借用 "+n,person:"王",quantity:2,unit:"個",direction:"borrowed"}});
  await click("[data-view=open]");await click("#next");await layout();
  assert.equal(await page.locator("#items tr").count(),1);await click("#prev");
  await page.keyboard.press("Control+f");
  await page.keyboard.type("9");await page.waitForFunction(()=>document.querySelectorAll("#items tr").length===1);
  await click("#items td button");
  const stale=cli("query",{text:"9"}),id=stale.items[0].id;
  cli("update",{revision:stale.revision,id,item:{person:"林"}});
  await click("#record");
  assert(await page.locator("#returnBox [role=alert]").textContent());
  assert(await page.isDisabled("#record"));
  await page.keyboard.press("Escape");await wait();
  assert((await page.locator("#items").textContent()).includes("林"));
  assert.equal(cli("query",{text:"9"}).items[0].remaining,2);
  assert.deepEqual(errors,[]);
  console.log(engine,locale,width,"新增、欄位驗證、分次歸還、撤回、改期、還清、刪除、搜尋、翻頁、試算表複製、過期資料保護通過");
 }finally{await page.close();fs.rmSync(root,{recursive:true,force:true})}
}
(async()=>{
 for(const [engine,cases] of [["webkit",[["zh-TW",1000],["ja",375]]],["chromium",[["en",720],["ko",390]]]]){
  const browser=await pw[engine].launch(engine==="webkit"?{executablePath:process.env.GAMES_WEBKIT_BIN}:{});
  try{for(const [locale,width] of cases)await check(browser,engine,locale,width)}
  finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
