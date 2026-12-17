"use strict";
// 固定閏年日期，僅代替原生行程資料來源。
const fs=require("node:fs"), assert=require("node:assert/strict");
const {webkit,chromium}=require("playwright");
const read=path=>fs.readFileSync(path,"utf8");
async function check(browser,locale,engine){
  const page=await browser.newPage({locale,timezoneId:"UTC",viewport:{width:375,height:700}});
  const errors=[];
  page.on("pageerror",err=>errors.push(err.message));
  await page.clock.setFixedTime(new Date("2028-02-29T12:00:00Z"));
  await page.setContent(read("apps/calendar/index.html").replace('<script defer src="/app.js"></script>',""));
  await page.addStyleTag({content:read("linux/webview/controls.css")});
  await page.evaluate(()=>{
    const events=Array.from({length:6},(_,i)=>({id:String(i),title:i===0?"Review":"Meeting "+i+" 行程".repeat(20),category:i%4,date:"2028-02-29",time:i?"1"+i+":30":""}));
    events[1].end="14:00";
    events[2].time=events[1].time;
    events.push({id:"7",title:"March",category:0,date:"2028-03-01",time:"07:30"});
    window.webkit={messageHandlers:{documentEditor:{postMessage:async raw=>{
      const input=JSON.parse(raw);
      if(input.op==="save"){
        window.lastSave=input;
        if(input.event.id==="0")events[0]={...events[0],title:"Review updated"};
        return JSON.stringify({error:"calendar_changed"});
      }
      return JSON.stringify({events,revision:"r1",repeat_limit:52,overlap_ids:["1","2","3"],same_start_ids:["1","2"]});
    }}}};
  });
  await page.addScriptTag({content:read("apps/calendar/calendar.js")});
  await page.addScriptTag({content:read("linux/webview/controls.js")});
  const view=i=>page.click("#views button:nth-child("+i+")");
  const size=async(width)=>page.setViewportSize({width,height:700});
  async function bounds(label){
    const overflow=await page.evaluate(()=>[...document.querySelectorAll("html,.cell,.day-count,.mini,.month-card,.agenda button,.controls,.weekdays span")].filter(e=>e.clientWidth>0&&e.scrollWidth>e.clientWidth+1).map(e=>[e.className,e.scrollWidth,e.clientWidth]));
    assert.deepEqual(overflow,[],locale+" "+label+" "+JSON.stringify(overflow));
  }
  async function shot(name){
    if(process.env.CALENDAR_SHOTS && locale==="zh-TW" && engine==="webkit")await page.screenshot({path:process.env.CALENDAR_SHOTS+"/"+name+".png"});
  }
  for(const w of [320,375,640,651,810,980,1280]){
    await size(w);await bounds("月 "+w);
    const day=page.locator(".cell.selected");
    const compact=await day.locator(".day-count").isVisible();
    assert.equal(compact,w<=375 || (w>650&&w<=810));
    assert.equal(await day.locator(compact?".day-count":".more").innerText(),compact?"6":"+4");
    if(w===375||w===980)await shot("month"+w);
    await day.locator(compact?".day-count":".more").click();
    assert.equal(await page.locator("#detail li").count(),6);
    await bounds("日 "+w);
    await view(2);await bounds("週 "+w);
    assert.equal(await page.locator(".week .event-chip").count(),7);
    if(w===375)await shot("week");
    await view(4);await bounds("年 "+w);
    assert.equal(await page.locator(".month-card").count(),12);
    assert.equal(await page.locator(".month-card .marked").count(),2);
    if(w===980)await shot("year");
    await page.click(".month-card:nth-child(2)");await page.click("#today");
  }
  await size(320);
  await page.click("#add");
  await page.fill("#name","例會");
  assert.ok(await page.isHidden("#repeat-count"));
  await page.selectOption("#repeat","monthly");
  await page.fill("#repeat-count","53");
  assert.ok(!await page.locator("#form").evaluate(e=>e.checkValidity()));
  await page.fill("#repeat-count","3");
  assert.ok(await page.locator("#editor").evaluate(e=>e.scrollWidth<=e.clientWidth+1));
  await shot("repeat");
  await page.click("#save");
  const series=await page.evaluate(()=>window.lastSave);
  assert.deepEqual(series.repeat,{frequency:"monthly",count:3});
  assert.equal(series.revision,"r1");
  await page.click("#cancel");
  await page.check("#overlaps");
  await view(1);
  assert.equal(await page.locator("#detail .event-name").count(),3);
  await bounds("重疊");
  await page.locator("#detail button").first().click();
  assert.ok(await page.isHidden("#repeat-fields"));
  assert.equal(await page.inputValue("#end"),"14:00");
  assert.ok(await page.locator("#editor").evaluate(e=>e.scrollWidth<=e.clientWidth+1));
  await page.fill("#end","11:30");
  assert.equal(await page.locator("#form").evaluate(e=>e.checkValidity()),false);
  await page.check("#all-day");
  assert.ok(await page.isHidden("#end"));
  assert.equal(await page.locator("#form").evaluate(e=>e.checkValidity()),true);
  await page.uncheck("#all-day");
  await page.fill("#end","12:20");
  await page.click("#save");
  assert.equal(await page.evaluate(()=>window.lastSave.event.end),"12:20");
  assert.equal(await page.evaluate(()=>window.lastSave.previous.end),"14:00");
  await page.click("#cancel");
  await page.locator("#detail button").first().click();
  await page.fill("#name","Next meeting");
  await page.click("#duplicate");
  assert.equal(await page.inputValue("#when"),"2028-03-07T11:30");
  assert.equal(await page.inputValue("#end"),"14:00");
  assert.ok(await page.isHidden("#remove") && await page.isHidden("#duplicate"));
  assert.ok(await page.evaluate(()=>window.lastSave.previous));
  await page.click("#save");
  const copy=await page.evaluate(()=>window.lastSave);
  assert.ok(!copy.repeat);
  assert.equal(copy.revision,"r1");
  assert.equal(copy.previous,undefined);
  assert.deepEqual(copy.event,{id:"",title:"Next meeting",time:"11:30",end:"14:00",category:1,date:"2028-03-07"});
  await page.click("#cancel");
  await page.uncheck("#overlaps");
  await size(1280);
  await page.check("#same-start");
  await view(1);
  assert.equal(await page.locator("#detail .event-name").count(),2);
  await page.fill("#search","Meeting 1");
  assert.equal(await page.locator("#detail .event-name").count(),1);
  await page.uncheck("#same-start");
  await view(3);
  await page.fill("#search","Review");
  assert.equal(await page.locator(".cell .event-chip").count(),1);
  await page.click(".cell .event-chip");
  assert.equal(await page.inputValue("#name"),"Review");
  await page.click("#duplicate");
  assert.equal(await page.inputValue("#when"),"2028-03-07");
  assert.ok(await page.isChecked("#all-day"));
  await page.click("#cancel");
  assert.deepEqual(await page.evaluate(()=>window.lastSave),copy);
  await page.click(".cell .event-chip");
  assert.equal(await page.inputValue("#when"),"2028-02-29");
  assert.ok(await page.isVisible("#remove"));
  await page.fill("#name","Review draft");
  await page.click("#save");
  assert.equal(await page.evaluate(()=>window.lastSave.previous.title),"Review");
  assert.equal(await page.inputValue("#name"),"Review draft");
  await page.click("#cancel");
  await page.click("#refresh");
  assert.match(await page.locator(".cell .event-chip").innerText(),/Review updated/);
  await view(4);assert.equal(await page.locator(".month-card .marked").count(),1);
  await page.locator("#filters input").first().uncheck();
  assert.equal(await page.locator(".month-card .marked").count(),0);
  assert.deepEqual(errors,[]);await page.close();console.log(engine,locale,"通過");
}
(async()=>{
  for(const [engine,type] of Object.entries({webkit,chromium})){
    const browser=await type.launch({executablePath:process.env["CALENDAR_"+engine.toUpperCase()]});
    try{for(const locale of ["zh-TW","en","ja","ko"])await check(browser,locale,engine);}
    finally{await browser.close();}
  }
})().catch(e=>{console.error(e);process.exitCode=1});
