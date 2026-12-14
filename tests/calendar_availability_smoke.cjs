"use strict";
// 使用測試專用 XDG_DATA_HOME，經正式日曆橋接命令核對空檔與寫回。
const assert=require("node:assert/strict"),fs=require("node:fs");
const {execFileSync}=require("node:child_process");
const {webkit,chromium}=require("playwright");
const binary=process.argv[2];
const root=process.argv[3];
assert(binary && root && root.startsWith("/"));
const packages=JSON.parse(execFileSync(binary,["--bundled-apps-json"],{encoding:"utf8",maxBuffer:16*1024*1024}));
const {view}=JSON.parse(packages.find(pkg=>pkg.id==="office.calendar").package);
const digest=require("node:crypto").createHash("sha256").update(JSON.stringify(view)).digest("hex");
const upgrades=fs.readFileSync("apps/bundled-view-updates.tsv","utf8").split("\n").filter(row=>row.startsWith("office.calendar\t"));
assert(upgrades.length && upgrades.every(row=>row.endsWith(digest)));
async function check(engine,browser,locale,width){
  const page=await browser.newPage({locale,timezoneId:"UTC",viewport:{width,height:680}});
  const errors=[];
  page.on("pageerror",err=>errors.push(err.message));
  page.setDefaultTimeout(5000);
  const env={...process.env,XDG_DATA_HOME:root+"/"+engine.name()+"-"+locale};
  const call=input=>execFileSync(binary,["--calendar-ui"],{input,encoding:"utf8",env});
  const day="2028-02-29";
  const block=(time,end)=>call(JSON.stringify({op:"save",event:{id:"",date:day,title:"Test",category:2,time,end}}));
  block("09:00","10:15");
  block("12:00","13:00");
  await page.clock.setFixedTime(new Date(day+"T12:00:00Z"));
  await page.setContent(view.html.replace('<script defer src="/app.js"></script>',""));
  await page.exposeFunction("calendarCall",call);
  await page.evaluate(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage:window.calendarCall}}}}));
  await page.addStyleTag({content:fs.readFileSync("linux/webview/controls.css","utf8")});
  await page.addScriptTag({content:view.script});
  await page.addScriptTag({content:fs.readFileSync("linux/webview/controls.js","utf8")});
  await page.waitForSelector("#refresh:enabled");
  await page.click("#find-free");
  assert.equal(await page.inputValue("#free-from"),day);
  assert.equal(await page.textContent("#weekdays-label"),{"zh-TW":"只查週一至週五",en:"Monday to Friday only",ja:"月曜から金曜のみ",ko:"월요일부터 금요일만"}[locale]);
  await page.fill("#duration","45");
  await page.fill("#buffer","10");
  await page.selectOption("#align","30");
  await page.check("#free-weekdays");
  await page.click("#free-submit");
  await page.waitForSelector("#slots button");
  assert.equal(await page.locator("#slots button").count(),2);
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth &&
    document.querySelector("#availability").scrollWidth<=document.querySelector("#availability").clientWidth));
  assert.match(await page.locator("#slots button").first().textContent(),/10:30–11:50/);
  await page.click("#slots button");
  assert.equal(await page.inputValue("#when"),day+"T10:30");
  assert.equal(await page.inputValue("#end"),"11:15");
  assert.equal(JSON.parse(call('{"op":"list"}')).events.length,2);
  await page.fill("#name","Meeting");
  await page.click("#save");
  await page.waitForSelector("#editor",{state:"hidden"});
  assert.equal(JSON.parse(call('{"op":"list"}')).events[2].end,"11:15");
  await page.click("#find-free");
  await page.fill("#buffer","0");
  await page.selectOption("#align","1");
  await page.uncheck("#free-weekdays");
  await page.fill("#free-to","2028-03-14");
  await page.click("#free-submit");
  await page.click("#more-free");
  await page.waitForSelector("#slots button:nth-child(16)");
  await page.fill("#duration","60");
  assert.equal(await page.locator("#slots button").count(),0);
  await page.click("#free-submit");
  await page.click("#slots button");
  block("11:00","12:00");
  await page.fill("#name","Conflict");
  await page.click("#save");
  await page.waitForSelector("#save:enabled");
  assert(await page.isVisible("#editor"));
  assert.equal(JSON.parse(call('{"op":"list"}')).events.length,4);
  assert.deepEqual(errors,[]);
  await page.close();
  console.log(engine.name(),locale,width,"空檔、分頁、預填、確認寫入及衝突保護通過");
}
(async()=>{
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch();
    try{for(const [locale,width] of [["zh-TW",840],["en",320],["ja",375],["ko",640]])await check(engine,browser,locale,width);}
    finally{await browser.close();}
  }
})().catch(e=>{console.error(e);process.exitCode=1;});
