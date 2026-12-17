"use strict";
const assert=require("node:assert/strict");
const {execFileSync,spawnSync}=require("node:child_process");
const {chromium,webkit}=require("playwright");
const bin=process.argv[2],name="energy_cost";
const run=(args,input)=>execFileSync(bin,args,{input,encoding:"utf8",maxBuffer:32*1024*1024});
const {view}=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="utilities.energy-cost").package);
const item={name:"螢幕",quantity:2,watts:"40",hours:"8",standby:"0.5"};
const fan={name:"電風扇",watts:"50",hours:"6"};
const req={days:30,rate:"3.5",items:[item,fan]};
const calc=change=>JSON.parse(run(["--energy-cost","-"],JSON.stringify({...req,...change})));
const result=calc({});
assert.deepEqual(result.total,{active_kwh:"28.200",standby_kwh:"0.480",kwh:"28.680",cost:"100.38",standby_cost:"1.68"});
assert.equal(calc({items:[{...item,hours:"24"}]}).total.standby_cost,"0.00");
assert.equal(calc({items:[{...item,hours:"0"}]}).total.standby_kwh,"0.720");
assert.equal(calc({items:Array(24).fill({...fan,watts:"0.01",hours:"1"})}).total.kwh,"0.007");
const time_of_use={peak_hours:"8",peak_rate:"5",off_peak_rate:"2"};
const timed={...req,time_of_use,items:[{...item,peak_hours:"4"},{...fan,peak_hours:"2"}]};
const comparison=calc(timed);
assert.deepEqual(comparison.total.time_of_use,{peak_kwh:"12.720",off_peak_kwh:"15.960",peak_cost:"63.60",off_peak_cost:"31.92",standby_cost:"1.32",cost:"95.52",savings:"4.86"});
const partial={...timed,items:timed.items.map((it,i)=>({...it,active_days:i?0:20}))};
const mixed=calc(partial);
assert.deepEqual(mixed.total,{active_kwh:"12.800",standby_kwh:"0.560",kwh:"13.360",cost:"46.76",standby_cost:"1.96",
 time_of_use:{peak_kwh:"6.560",off_peak_kwh:"6.800",peak_cost:"32.80",off_peak_cost:"13.60",cost:"46.40",standby_cost:"1.60",savings:"0.36"}});
assert.deepEqual(mixed.items.map(row=>row.active_days),[20,0]);
assert.deepEqual(calc({items:req.items.map(it=>({...it,active_days:30}))}).total,result.total);
assert.equal(calc({items:[{...item,active_days:0}]}).total.kwh,"0.720");
const single=(duration,h)=>calc({time_of_use:{...time_of_use,peak_hours:duration},items:[{...item,peak_hours:h}]}).total.time_of_use;
assert.equal(single("24","8").savings,"-29.52");
assert.equal(single("0","0").cost,"39.36");
assert.equal(single("4.25","4").peak_kwh,"9.608");
for(const bad of [{time_of_use},{items:timed.items},{...timed,time_of_use:{...time_of_use,peak_hours:"24.01"}},
 ...["9","6.01","-1","1.001"].map(peak_hours=>({time_of_use,items:[{...fan,peak_hours}]})),
 {time_of_use,items:[{...item,hours:"23",peak_hours:"6"}]},{items:[]},{items:Array(25).fill(fan)},{days:0},{days:367},{rate:"1.00001"},{rate:"-1"},
 ...[{active_days:-1},{active_days:31},{active_days:1.5},{active_days:"2"},{name:" "},{quantity:0},{quantity:1000},{watts:"1e3"},{hours:"24.01"},{standby:"-2"}].map(data=>({items:[{...item,...data}]}))]){
 assert.notEqual(spawnSync(bin,["--energy-cost",JSON.stringify({...req,...bad})]).status,0);
}
for(const [request,expected] of [[req,result],[timed,comparison],[partial,mixed]]){
const args={request:JSON.stringify(request)};
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify(args)])),expected);
for(const q of ["app:家電用電估算","electricity cost","待機耗電","分時電價","time of use","時間帯別料金","시간대별 요금","家電の電気代","가전 전기 요금"]){
 assert.equal(JSON.parse(run(["--find-tools",q,"--json","--limit","1"])).matches[0].tool.name,name,q);
}
for(const mode of [["--allow",name],["--allow",name,"--defer-tools"],["--desktop-agent"]]){
 const params={name,arguments:args};
 const messages=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"},{method:"tools/call",id:2,params:mode.includes("--defer-tools")?{name:"agenticos.call",arguments:params}:params}];
 const reply=run(["--mcp",...mode],messages.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n");
 assert.deepEqual(JSON.parse(reply.trim().split("\n").pop()).result.structuredContent,expected);
}
}
(async()=>{for(const engine of [chromium,webkit]){
 const b=await engine.launch(engine===webkit&&process.env.WEBKIT_BIN?{executablePath:process.env.WEBKIT_BIN}:{});
 try{for(const locale of ["zh-TW","en","ja","ko"]){
  const page=await b.newPage({locale,viewport:{width:840,height:620}});
  page.setDefaultTimeout(3000);
  const errors=[];page.on("pageerror",e=>errors.push(e.message));
  await page.setContent(view.html.replace('<script defer src="/app.js"></script>',""));
  await page.addScriptTag({content:view.script});
  assert.equal(await page.locator(".track").count(),2);
  assert(await page.evaluate(()=>document.documentElement.scrollHeight<=innerHeight));
  if(process.env.SHOT&&locale==="zh-TW"&&engine===chromium)await page.screenshot({path:process.env.SHOT});
  await page.evaluate(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage(text){window.report=text;return "OK"}}}}}));
  const summary=()=>page.locator("strong").allTextContents();
  assert.deepEqual(await summary(),["100.38","28.680 kWh","1.68"]);
  await page.check("#compare");
  const amounts=()=>page.locator("#comparison b").allTextContents();
  assert.deepEqual(await amounts(),["95.52","4.86","12.720 / 15.960"]);
  assert.deepEqual(await summary(),["100.38","28.680 kWh","1.32"]);
  await page.click("#copy");
  assert((await page.evaluate(()=>window.report)).endsWith("12.720\t15.960\t95.52\t4.86\t1.32"));
  if(process.env.PEAK_SHOT&&locale==="zh-TW"&&engine===chromium)await page.screenshot({path:process.env.PEAK_SHOT,fullPage:true});
  const active=i=>page.locator(".row").nth(i).locator("input").nth(5);
  await active(0).fill("20");await active(1).fill("0");
  assert.deepEqual(await summary(),["46.76","13.360 kWh","1.60"]);
  assert.deepEqual(await amounts(),["46.40","0.36","6.560 / 6.800"]);
  await page.click("#copy");
  const lines=(await page.evaluate(()=>window.report)).split("\n").slice(2).map(line=>line.split("\t"));
  assert(lines.every(line=>line.length===16));
  assert.deepEqual(lines.slice(1,3).map(line=>line[5]),["20","0"]);
  await page.fill("#days","19");
  assert(await page.isDisabled("#copy"));
  await active(0).fill("");
  assert.equal(await active(0).getAttribute("placeholder"),"19");
  assert(await page.isEnabled("#copy"));
  await page.fill("#days","30");await active(1).fill("");
  await page.fill("#duration","24");
  assert(await page.isDisabled("#copy"));
  await page.locator(".row").first().locator("input").last().fill("8");
  await page.locator(".row").last().locator("input").last().fill("6");
  assert.deepEqual(await amounts(),["143.40","-43.02","28.680 / 0.000"]);
  await page.setViewportSize({width:340,height:650});
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await page.click("#reset");
  assert(await page.isHidden("#comparison"));
  const fields=page.locator(".row").first().locator("input");
  await fields.nth(3).fill("24.01");
  assert(await page.isDisabled("#copy"));
  await fields.nth(3).fill("0");
  await fields.first().fill("=1+1");
  await page.click("#copy");
  const text=await page.evaluate(()=>window.report);
  assert(text.includes("\n'=1+1\t"));
  const {kwh,cost,standby_cost}=calc({items:[{...item,hours:"0"},fan]}).total;
  assert.deepEqual(await summary(),[cost,kwh+" kWh",standby_cost]);
  await page.fill("#rate","0");
  assert.deepEqual(await summary(),["0.00",kwh+" kWh","0.00"]);
  await page.click("#add");
  assert(await page.isDisabled("#copy"));
  await page.locator(".row button").last().click();
  await page.locator(".row button").last().click();
  assert(await page.locator(".row button").first().isDisabled());
  await page.click("#reset");
  assert.equal(await page.locator(".row").count(),2);
  assert.deepEqual(errors,[]);await page.close();
  console.log(engine.name(),locale,"通過");
 }}finally{await b.close()}
}})().catch(e=>{console.error(e);process.exitCode=1});
