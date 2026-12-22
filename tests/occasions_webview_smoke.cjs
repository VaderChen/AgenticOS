"use strict";
// 從正式套件取介面，使用隔離帳號的 CLI 處理請求。
const assert=require("node:assert/strict"),fs=require("node:fs"),os=require("node:os"),path=require("node:path");
const pw=require("playwright-core"),exec=require("node:child_process").execFileSync;
const bin=process.argv[2]||"target/debug/agenticos";
const catalog=JSON.parse(exec(bin,["--bundled-apps-json"],{maxBuffer:64*1024*1024}));
const app=JSON.parse(catalog.find(a=>a.id==="office.occasions").package);
async function check(browser,engine,locale,width){
 const root=fs.mkdtempSync(path.join(os.tmpdir(),"occasions-"));
 const env={...process.env,HOME:root,XDG_DATA_HOME:root};
 const cli=(op,params={})=>JSON.parse(exec(bin,["--occasions-ui"],{env,input:JSON.stringify({op:"occasion_"+op,...params})}));
 const compact=width===796;
 const page=await browser.newPage({locale,viewport:{width,height:compact?478:650}});
 const errors=[],clips=[];
 page.on("pageerror",e=>errors.push(e.message));page.setDefaultTimeout(5000);
 const wait=()=>page.waitForSelector("main:not([aria-busy])");
 const click=async selector=>{await page.click(selector);await wait()};
 const shot=async tag=>{
  if(process.env.OCCASIONS_SHOTS)await page.screenshot({path:path.join(process.env.OCCASIONS_SHOTS,[engine,locale,tag].join("-")+".png")});
 };
 const layout=async()=>assert.deepEqual(await page.evaluate(()=>["html","main","section","dialog[open]","#items","#days",".row"].filter(s=>{
  const e=document.querySelector(s);return e&&e.scrollWidth>e.clientWidth+1;
 })),[]);
 try{
  await page.route("**/*",route=>route.fulfill(route.request().url().endsWith("/app.js")?
   {body:app.view.script,contentType:"application/javascript;charset=utf-8"}:
   {body:app.view.html,contentType:"text/html;charset=utf-8",headers:{"Content-Security-Policy":"default-src 'none';style-src 'unsafe-inline';script-src 'self'"}}));
  await page.exposeFunction("exchange",msg=>{
   if(msg.startsWith("clip\n")){clips.push(msg);return "OK"}
   const {op,...params}=JSON.parse(msg);
   return JSON.stringify(cli(op.slice(9),params));
  });
  await page.addInitScript(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage:window.exchange}}}}));
  await page.goto("https://occasions.test/");await wait();
  assert.equal(await page.title(),app.name[locale]);
  await page.waitForSelector("#empty:visible");await layout();
  await page.keyboard.press("Control+n");await page.waitForSelector("#editor[open]");await layout();

  await page.fill("#name","=假日 <b>測試</b>");
  await page.selectOption("#kind","birthday");
  await page.fill("#date","2000-02-29");await page.waitForSelector("#leapRow:visible");
  await page.selectOption("#leap","mar1");
  await page.fill("#note","私人欄位");
  await page.check("#daybook");await click("#save");
  await page.waitForSelector("#items .birthday");
  assert.equal(await page.locator(".name").textContent(),"=假日 <b>測試</b>");
  assert.equal(await page.locator(".name b").count(),0);
  const first=cli("query").items[0];
  assert(first.leap==="mar1"&&first.daybook);
  await click("#copy");assert.equal(clips.length,1);
  assert(clips[0].includes("'=假日")&&!clips[0].includes("私人欄位"));
  await click(".birthday");await shot("edit");await layout();
  if(compact)assert(await page.evaluate(()=>{
   const box=s=>document.querySelector(s).getBoundingClientRect();
   return box("#save").bottom<box("#editor").bottom&&box("#days").bottom<box("aside").bottom;
  }),"矮視窗須看得到編輯操作列與最後一排日期");
  await click("#remove");
  assert.equal(await page.locator("#confirm :focus").getAttribute("value"),"keep");
  await page.keyboard.press("Escape");await page.waitForSelector("#confirm",{state:"hidden"});
  assert.equal(cli("query").total,1);
  await page.fill("#name","小晴生日");await click("#save");
  const base=cli("query").today;
  for(const [i,name] of ["新家落成","環島旅行","音樂會","攝影社","朋友聚餐","電影首映","家庭日","第一次登山"].entries()){
   const date=await page.evaluate(([s,n])=>{
    const e=document.createElement("input");e.type="date";e.value=s;e.stepUp(n);return e.value;
   },[base,i*3]);
   const kind=i%3===0?"anniversary":"once";
   cli("create",{revision:cli("query").revision,item:{name,date,kind}});
  }
  await click("#refresh");await layout();await shot("list");
  assert.equal(await page.locator(".row").count(),7);
  await click("#next");assert.equal(await page.locator(".row").count(),2);
  await click("#prev");
  if(await page.isVisible("#strip")){
   await click('#days button[data-date="'+base+'"]');
   assert.equal(await page.locator(".row").count(),cli("query",{on:base}).total);
   await click('#days button[data-date="'+base+'"]');
   assert.equal(await page.locator(".row").count(),7);
  }else{
   await page.fill("#on",base);await page.dispatchEvent("#on","change");await wait();
   assert.equal(await page.locator(".row").count(),cli("query",{on:base}).total);
  }
  await click('[data-view="today"]');
  assert.equal(await page.locator(".row").count(),cli("query",{view:"today"}).total);
  await click('[data-view="all"]');await page.selectOption("#filter","birthday");await wait();
  assert.equal(await page.locator(".row").count(),1);
  await page.selectOption("#filter","any");await wait();
  await page.keyboard.press("Control+f");assert(await page.locator("#query").evaluate(e=>e===document.activeElement));
  await page.fill("#query","私人欄位");await page.keyboard.press("Enter");await wait();
  assert.equal(await page.locator(".name").textContent(),"小晴生日");
  await click(".birthday");await click("#remove");await click("#confirm [value=delete]");
  await page.waitForSelector("main:not([aria-busy]) #empty:visible");
  assert.equal(cli("query").total,8);await click("#start");
  await click(".row:first-of-type");await page.fill("#name","新的名稱");
  cli("create",{revision:cli("query").revision,item:{name:"同時新增",date:base}});
  await click("#save");
  assert(await page.locator("#invalid").innerText());
  assert(await page.locator("#save").isDisabled());
  await click("#cancel");await click("#refresh");assert.equal(cli("query",{text:"新的名稱"}).total,0);
  assert.equal(cli("query").total,9);await layout();assert.deepEqual(errors,[]);
  console.log(engine,locale,width,"紀念日編輯、閏日、跳日、複製、分頁、篩選、刪除取消、衝突防護及排版通過");
 }finally{await page.close();fs.rmSync(root,{recursive:true,force:true})}
}
(async()=>{
 for(const [engine,cases] of [["webkit",[["zh-TW",796],["ja",375]]],["chromium",[["en",960],["ko",320]]]]){
  const browser=await pw[engine].launch(engine==="webkit"?{executablePath:process.env.GAMES_WEBKIT_BIN}:{});
  try{for(const [locale,width] of cases)await check(browser,engine,locale,width)}
  finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
