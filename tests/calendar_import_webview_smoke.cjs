"use strict";
// 使用內建頁面與正式行程指令，僅替換作業系統的原生選檔動作。
const {chromium,webkit}=require("playwright"), fs=require("node:fs"), assert=require("node:assert/strict");
const {execFileSync}=require("node:child_process"),path=require("node:path"),os=require("node:os");
const binary=process.argv[2],read=name=>fs.readFileSync(name,"utf8");
const packages=JSON.parse(execFileSync(binary,["--bundled-apps-json"],{encoding:"utf8",maxBuffer:16*1024*1024}));
const {view}=JSON.parse(packages.find(pkg=>pkg.id==="office.calendar").package);
assert.equal(view.script,read("apps/calendar/calendar.js"));
assert.equal(view.html,read("apps/calendar/index.html"));
const row=(title,time,extra="")=>"BEGIN:VEVENT\nSUMMARY:"+title+"\nDTSTART"+time+"\n"+extra+"END:VEVENT\n";
const source="BEGIN:VCALENDAR\nVERSION:2.0\n"+row("專案里程碑",":20280229T010000Z","DTEND:20280229T020000Z\n")
  +row("文件校對",";TZID=Asia/Tokyo:20280229T104500")+row("產品發表日",";VALUE=DATE:20280301")
  +row("產品發表日",";VALUE=DATE:20280301")+row("週會",":20280229T150000","RRULE:FREQ=WEEKLY\n")
  +row("<img src=x onerror=alert(1)>",":20280229T163000")+"END:VCALENDAR";
async function exercise(engine,browser,width,locale){
  const home=fs.mkdtempSync(path.join(os.tmpdir(),"calendar-import-"));
  const page=await browser.newPage({locale,timezoneId:"Asia/Taipei",viewport:{width,height:width<500?710:820}});
  try{
    const errors=[];
    page.on("pageerror",error=>errors.push(error.message));
    page.setDefaultTimeout(5000);
    const env={...process.env,XDG_DATA_HOME:home,HOME:home};
    const call=input=>execFileSync(binary,["--calendar-ui"],{input:JSON.stringify(input),encoding:"utf8",env});
    let cancel=true;
    await page.exposeFunction("calendarCall",s=>s==="ics-open"?(cancel?"C":JSON.stringify({icalendar:source})):call(JSON.parse(s)));
    await page.setContent(view.html.replace('<script defer src="/app.js"></script>',""));
    await page.evaluate(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage:window.calendarCall}}}}));
    await page.addStyleTag({content:read("linux/webview/controls.css")});
    await page.addScriptTag({content:view.script});
    await page.addScriptTag({content:read("linux/webview/controls.js")});
    await page.click("#import-open");
    await page.click("#import-file");
    await page.waitForSelector("#import-file:enabled");
    assert.equal(await page.inputValue("#import-text"),"");
    await page.selectOption("#import-category","2");
    cancel=false;
    await page.click("#import-file");
    await page.waitForSelector("#import-row-3:enabled");
    const selected=()=>page.locator("#import-rows input:checked").evaluateAll(els=>els.map(el=>Number(el.value)));
    assert.deepEqual(await selected(),[3,6]);
    assert.equal(await page.locator("#import-rows img").count(),0);
    assert.equal(await page.locator("#import-rows input:disabled").count(),2);
    assert(await page.locator("#import-all").evaluate(el=>el.indeterminate));
    await page.click("#import-all");
    assert.deepEqual(await selected(),[1,2,3,6]);
    await page.click("#import-all");
    assert(await page.isDisabled("#import-apply"));
    await page.click("#import-row-1");
    await page.click("#import-row-3");
    assert.equal(await page.evaluate(()=>document.getElementById("ics-import").scrollWidth>document.getElementById("ics-import").clientWidth+1),false);
    if(process.env.CALENDAR_SHOTS && locale==="zh-TW")await page.screenshot({path:path.join(process.env.CALENDAR_SHOTS,engine+"-"+width+".png")});
    await page.fill("#import-zone","UTC");
    assert(await page.isDisabled("#import-apply"));
    await page.click("#import-preview");
    await page.waitForSelector("#import-row-3:enabled");
    assert.match(await page.innerText("#import-rows"),/01:00/);
    await page.keyboard.press("Escape");
    await page.waitForSelector("#ics-import",{state:"hidden"});
    assert.equal(JSON.parse(call({op:"list"})).events.length,0);
    await page.click("#import-open");
    await page.fill("#import-text",source);
    await page.click("#import-preview");
    await page.waitForSelector("#import-row-3:enabled");
    call({op:"save",event:{id:"",title:"先前資料",date:"2027-09-01",category:0,time:""}});
    await page.click("#import-apply");
    await page.waitForSelector("#import-status.warning");
    assert.equal(JSON.parse(call({op:"list"})).events.length,1);
    await page.click("#import-preview");
    await page.waitForSelector("#import-row-3:enabled");
    await page.click("#import-row-6");
    await page.click("#import-apply");
    await page.waitForSelector("#ics-import",{state:"hidden"});
    await page.waitForFunction(()=>document.querySelector("#summary .event-name")?.textContent==="產品發表日");
    await page.click("#views button:first-child");
    await page.waitForSelector("#detail .event-name");
    assert.match(await page.innerText("#detail"),/產品發表日/);
    assert.equal(JSON.parse(call({op:"list"})).events.length,2);
    assert.deepEqual(errors,[]);
    console.log(engine,locale,width,"匯入預覽、勾選、取消、改時區、版本衝突及重新預覽通過");
  }finally{await page.close();fs.rmSync(home,{recursive:true,force:true});}
}
(async()=>{
  for(const [name,engine] of Object.entries({webkit,chromium})){
    const browser=await engine.launch({executablePath:process.env["CALENDAR_"+name.toUpperCase()]});
    try{for(const [width,locale] of [[375,"zh-TW"],[1060,"zh-TW"],[320,"en"],[400,"ja"],[640,"ko"]])await exercise(name,browser,width,locale);}
    finally{await browser.close();}
  }
})().catch(error=>{console.error(error);process.exitCode=1;});
