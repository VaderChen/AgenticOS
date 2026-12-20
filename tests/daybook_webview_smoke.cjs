"use strict";
// 由正式套件取得網頁，在隔離資料目錄中實際呼叫查詢程式。
const assert=require("node:assert/strict"),fs=require("node:fs"),os=require("node:os"),path=require("node:path");
const pw=require("playwright-core"),exec=require("node:child_process").execFileSync;
const bin=process.argv[2]||"target/debug/agenticos";
const catalog=JSON.parse(exec(bin,["--bundled-apps-json"],{maxBuffer:64*1024*1024}));
const app=JSON.parse(catalog.find(a=>a.id==="office.daybook").package);
async function check(browser,engine,locale,width){
 const root=fs.mkdtempSync(path.join(os.tmpdir(),"daybook-"));
 const env={...process.env,HOME:root,XDG_DATA_HOME:root};
 const cli=(name,op,fields={})=>JSON.parse(exec(bin,["--"+name],{env,input:JSON.stringify({op,...fields})}));
 const page=await browser.newPage({locale,viewport:{width,height:640}});
 const errors=[],messages=[];
 page.on("pageerror",e=>errors.push(e.message));page.setDefaultTimeout(7000);
 const wait=()=>page.waitForSelector("main:not([aria-busy])");
 const click=async selector=>{await page.click(selector);await wait()};
 const select=async (id,v)=>{await page.selectOption(id,v);await wait()};
 const text=sel=>page.locator(sel).textContent();
 const layout=async()=>assert.deepEqual(await page.evaluate(()=>["html","main","aside","section","#scroll","#strip","#items"].filter(s=>{
  const e=document.querySelector(s);return e&&e.scrollWidth>e.clientWidth+1;
 })),[]);
 const shot=async tag=>{
  if(process.env.DAYBOOK_SHOTS)await page.screenshot({path:path.join(process.env.DAYBOOK_SHOTS,locale+"-"+tag+".png"),fullPage:true});
 };
 try{
  await page.route("**/*",route=>route.fulfill(route.request().url().endsWith("/app.js")?
   {body:app.view.script,contentType:"application/javascript;charset=utf-8"}:
   {body:app.view.html,contentType:"text/html;charset=utf-8",headers:{"Content-Security-Policy":"default-src 'none';style-src 'unsafe-inline';script-src 'self'"}}));
  await page.exposeFunction("exchange",async msg=>{
   if(!msg.startsWith("{")){messages.push(msg);return "OK"}
   const {op,...data}=JSON.parse(msg);
   assert.equal(op,"daybook_query");
   return JSON.stringify(cli("daybook-ui",op,data));
  });
  await page.addInitScript(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage:window.exchange}}}}));
  await page.goto("https://daybook.test/");await wait();
  assert.equal(await page.title(),app.name[locale]);
  await page.waitForSelector("#empty:visible");await layout();
  const now=await page.getAttribute("#today","datetime");
  const date=n=>{const d=new Date(now+"T00:00:00Z");d.setUTCDate(d.getUTCDate()+n);return d.toISOString().slice(0,10)};
  const add=(title,time)=>cli("calendar","calendar_create",{revision:cli("calendar","calendar_query").revision,
    event:{date:now,title,time,end:"11:00",category:1}});
  add("專案設計討論","10:00");add("部門週會","10:30");
  const tasks=Array.from({length:10},(_,i)=>({title:i?"工作項目 "+i:"=更新 <b>報告</b>",due:date(i===1?-1:i),list:"專案",important:!i,note:"私人備註"}));
  cli("tasks","task_create",{revision:"empty",tasks});
  cli("inventory","inventory_create",{revision:"empty",items:[{name:"補充包",quantity:2,unit:"套",expires:date(2),lot:"B2"}]});
  cli("lending","lending_create",{revision:"empty",item:{name:"測試器",quantity:1,unit:"台",start:date(-3),due:date(-1),person:"實驗室",direction:"lent"}});
  await click("#refresh");
  assert.equal(await text("#range"),"1–8 / 11");
  assert.equal(await page.locator("#items .conflict").count(),2);
  assert.equal(await page.locator("#items b").count(),0);
  await layout();await shot("list");
  await click("#copy");
  assert(messages[0].startsWith("clip\n")&&messages[0].includes("'=更新 <b>報告</b>")&&!messages[0].includes("私人備註"));
  await click("#items .open");assert.equal(messages[1],"daily-calendar");
  await click("#next");assert.equal(await text("#range"),"9–11 / 11");
  await click("#prev");assert.equal(await text("#range"),"1–8 / 11");
  add("會議室預約","09:30");await click("#next");
  assert.equal(await text("#range"),"1–8 / 12");
  await click("[data-view=overdue]");assert.equal(await page.locator("#items li").count(),2);
  await click("#week button:nth-child(3)");assert.equal(await page.locator("#items li").count(),2);
  await select("#source","inventory");assert.equal(await page.locator("#items li").count(),1);
  await click("#items .open");assert.equal(messages[2],"daily-inventory");
  await select("#days","31");await select("#source","any");
  await click("#later");await click("#week button:first-child");
  assert((await text("#items")).includes("工作項目 7"));await layout();
  await click("[data-view=all]");
  await page.keyboard.press("Control+f");assert(await page.evaluate(()=>document.activeElement.id==="query"));
  await page.fill("#query","b2");await page.keyboard.press("Enter");await wait();
  assert.equal(await page.locator("#items li").count(),1);
  assert((await text("#items")).includes("補充包"));
  fs.writeFileSync(path.join(root,"agenticos","calendar.json"),"[");
  await page.fill("#query","");await click("#filters button");
  assert((await text("#alert")).length>0);
  assert.equal(await page.locator("#items [data-source=calendar]").count(),0);
  await layout();await shot("partial");
  assert.deepEqual(errors,[]);
  console.log(engine,locale,width,"日期切換、重疊、分頁、資料變更、來源開啟、搜尋、複製與部分讀取通過");
 }finally{await page.close();fs.rmSync(root,{recursive:true,force:true})}
}
(async()=>{
 for(const [engine,cases] of [["webkit",[["zh-TW",980],["ja",375]]],["chromium",[["en",720],["ko",390]]]]){
  const browser=await pw[engine].launch(engine==="webkit"?{executablePath:process.env.GAMES_WEBKIT_BIN}:{});
  try{for(const [locale,width] of cases)await check(browser,engine,locale,width)}
  finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
