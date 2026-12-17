const assert=require("node:assert/strict"),{execFileSync,spawnSync}=require("node:child_process");
const {chromium,webkit}=require("playwright");
const bin=process.argv[2];
function run(args,input){return execFileSync(bin,args,{input,encoding:"utf8",maxBuffer:32*1024*1024})}
const pkg=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="utilities.trip-cost").package);
const req={km:"150",round_trip:true,people:3,tolls:"50",parking:"20",vehicle:{unit:"km_per_l",rate:"12",price:"31.5"},compare:{unit:"kwh_per_100km",rate:"16",price:"5"}};
const args={request:JSON.stringify(req)},name="trip_cost";
const result=JSON.parse(run(["--trip-cost","-"],args.request));
assert.deepEqual(result,{distance_km:"300.000",fees:"70.00",difference:"547.50",cheaper:"compare",
 vehicle:{energy:"25.000",unit:"L",energy_cost:"787.50",total:"857.50",per_km:"2.86",shares:[{count:1,amount:"285.84"},{count:2,amount:"285.83"}]},
 compare:{energy:"48.000",unit:"kWh",energy_cost:"240.00",total:"310.00",per_km:"1.03",shares:[{count:1,amount:"103.34"},{count:2,amount:"103.33"}]}});
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify(args)])),result);
assert(JSON.parse(run(["--find-tools","app:行車費用","--json"])).matches.some(x=>x.tool.name===name));
const digest=require("node:crypto").createHash("sha256").update(JSON.stringify(pkg.view)).digest("hex");
const updates=require("node:fs").readFileSync("apps/bundled-view-updates.tsv","utf8").split("\n").filter(v=>v.startsWith("utilities.trip-cost\t"));
assert(updates.length&&updates.every(v=>v.endsWith("\t"+digest)));
const rental={days:2,daily:"800",km_per_day:"100",excess_per_km:"3.5"};
const rented={...req,compare:{...req.compare,rental}};
const rentalArgs={request:JSON.stringify(rented)};
const priced=JSON.parse(run(["--trip-cost","-"],rentalArgs.request));
assert.deepEqual(priced.compare.rental,{days:2,base:"1600.00",excess_km:"100.000",overage:"350.00",total:"1950.00"});
assert.equal(priced.cheaper,"vehicle");
assert.equal(priced.difference,"1402.50");
assert.equal(priced.compare.total,"2260.00");
assert.deepEqual(priced.compare.shares,[{count:1,amount:"753.34"},{count:2,amount:"753.33"}]);
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify(rentalArgs)])),priced);
const electric={...req,vehicle:{unit:"km_per_kwh",rate:"6.25",price:"5",charging_loss_pct:"10"},compare:{...req.compare,charging_loss_pct:"10"}};
const electricArgs={request:JSON.stringify(electric)};
const charged=JSON.parse(run(["--trip-cost","-"],electricArgs.request));
assert.deepEqual(charged.vehicle,charged.compare);
assert.equal(charged.cheaper,"tie");
assert.deepEqual(charged.vehicle.charging,{loss_pct:"10.00",input_kwh:"53.333",loss_kwh:"5.333"});
assert.equal(charged.vehicle.energy,"48.000");
assert.equal(charged.vehicle.energy_cost,"266.67");
assert.equal(charged.vehicle.total,"336.67");
assert.deepEqual(charged.vehicle.shares,[{count:1,amount:"112.23"},{count:2,amount:"112.22"}]);
for(const query of ["充電損耗","EV charging loss","充電ロス","충전 손실"])
 assert.equal(JSON.parse(run(["--find-tools",query,"--limit","1","--json"])).matches[0].tool.name,name,query);
const measured={...rented,km:undefined,round_trip:false,odometer:{start:"12101.125",end:"12401.125"}};
const meterArgs={request:JSON.stringify(measured)};
assert.deepEqual(JSON.parse(run(["--trip-cost","-"],meterArgs.request)),priced);
for(const query of ["里程表讀數","odometer readings","走行距離計","주행 거리계"])
 assert.equal(JSON.parse(run(["--find-tools",query,"--limit","1","--json"])).matches[0].tool.name,name,query);
for(const [payload,expected] of [[args,result],[rentalArgs,priced],[electricArgs,charged],[meterArgs,priced]])
for(const mode of [["--allow",name],["--allow",name,"--defer-tools"],["--desktop-agent"]]){
 const params={name,arguments:payload};
 const msgs=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"},{method:"tools/call",id:2,params:mode.includes("--defer-tools")?{name:"agenticos.call",arguments:params}:params}];
 const reply=run(["--mcp",...mode],msgs.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n");
 assert.deepEqual(JSON.parse(reply.trim().split("\n").pop()).result.structuredContent,expected);
}
const quote=trip=>JSON.parse(run(["--trip-cost",JSON.stringify(trip)]));
for(const bad of [{km:"1"},{round_trip:true},{odometer:undefined},
 ...[{start:"0"},{start:"12",end:"12"},{start:"3",end:"2"},{start:"0",end:"0.0001"}].map(odometer=>({odometer}))])
 assert.notEqual(spawnSync(bin,["--trip-cost",JSON.stringify({...measured,...bad})]).status,0);
assert.equal(quote({...measured,odometer:{start:"0",end:"0.001"}}).distance_km,"0.001");
for(const car of [req.vehicle,...["100","-1","0.001",""].map(charging_loss_pct=>({...req.compare,charging_loss_pct}))]){
 const vehicle={charging_loss_pct:"10",...car};
 assert.notEqual(spawnSync(bin,["--trip-cost",JSON.stringify({...req,vehicle})]).status,0);
}
assert.equal(quote({...req,vehicle:{...req.compare,charging_loss_pct:"0"}}).vehicle.total,result.compare.total);
assert.equal(quote({...rented,compare:{...rented.compare,charging_loss_pct:"10"}}).compare.total,"2286.67");
assert.equal(quote({...req,vehicle:{...req.compare,charging_loss_pct:"99.99"}}).vehicle.charging.input_kwh,"480000.000");
const one={km:"1",vehicle:{unit:"l_per_100km",rate:"0.05",price:"10"}};
const rent=(r,km="1")=>({...one,km,vehicle:{...one.vehicle,rental:r}});
assert.equal(quote(rent({days:1,daily:"0"})).vehicle.total,"0.01");
assert.equal(quote(rent({...rental,km_per_day:"0",excess_per_km:"0.005"})).vehicle.rental.overage,"0.01");
assert.equal(quote(rent(rental,"200")).vehicle.rental.overage,"0.00");
for(const change of [{days:0},{days:1000},{daily:"1.001"},{km_per_day:undefined},{excess_per_km:undefined},{excess_per_km:"-1"}])
 assert.notEqual(spawnSync(bin,["--trip-cost",JSON.stringify(rent({...rental,...change}))]).status,0);
assert.equal(quote(one).vehicle.total,"0.01");
assert.equal(quote({...req,compare:req.vehicle}).cheaper,"tie");
assert.equal(quote({...req,round_trip:false}).vehicle.total,"463.75");
for(const bad of [{km:"0"},{people:0},{people:100},{parking:"1.001"},{tolls:"-1"},{km:"1e6"},{vehicle:{...req.vehicle,rate:"0"}},{compare:{...req.compare,unit:"km"}}])
 assert.notEqual(spawnSync(bin,["--trip-cost",JSON.stringify({...req,...bad})]).status,0);
(async()=>{for(const engine of [chromium,webkit]){
 const b=await engine.launch(engine===webkit&&process.env.WEBKIT_BIN?{executablePath:process.env.WEBKIT_BIN}:{});
 try{for(const locale of ["zh-TW","en","ja","ko"]){
  const page=await b.newPage({locale,viewport:{width:840,height:620}});
  page.setDefaultTimeout(3000);
  const errors=[];page.on("pageerror",e=>errors.push(e.message));
  await page.route("**/*",r=>r.fulfill(r.request().url().endsWith("/app.js")?{body:pkg.view.script,contentType:"text/javascript; charset=utf-8"}:{body:pkg.view.html,contentType:"text/html; charset=utf-8"}));
  await page.goto("https://trip.test/");
  await page.click("#example");
  assert.deepEqual(await page.locator("article strong").allTextContents(),[result.vehicle.total,result.compare.total]);
  assert((await page.textContent("#summary")).includes(result.difference));
  if(locale==="zh-TW"&&engine===chromium&&process.env.SHOT)await page.screenshot({path:process.env.SHOT,fullPage:true});
  assert(await page.evaluate(()=>document.documentElement.scrollHeight<=innerHeight));
  await page.evaluate(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage(text){window.report=text;return "OK"}}}}}));
  await page.click("#copy");
  assert(await page.evaluate(()=>window.report.startsWith("clip\n")&&window.report.includes("285.84")&&window.report.includes("285.83")));
  await page.check("#transit");
  assert(await page.isDisabled("#copy"));
  await page.fill("#fare","95");
  await page.fill("#transfer","10.01");
  assert.equal(await page.textContent("article:last-child strong"),"295.01");
  assert((await page.innerText("#summary")).includes("14.99"));
  await page.click("#copy");
  assert(await page.evaluate(()=>["98.34","98.33","295.01","14.99"].every(x=>window.report.includes(x))));
  await page.setViewportSize({width:340,height:650});
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await page.setViewportSize({width:840,height:620});
  if(locale==="zh-TW"&&engine===chromium&&process.env.TRANSIT_SHOT)
    await page.screenshot({path:process.env.TRANSIT_SHOT,fullPage:true});
  assert(await page.evaluate(()=>new Set([...document.querySelectorAll("article")].map(a=>a.offsetTop)).size===1));
  await page.fill("#fare","0");
  assert.equal(await page.textContent("article:last-child strong"),"10.01");
  await page.fill("#fare","2.001");
  assert(await page.isDisabled("#copy"));
  assert.equal(await page.locator("article").count(),0);
  await page.uncheck("#transit");
  assert(await page.isEnabled("#copy"));
  await page.fill("#km","12.5 + 8＋129.5");
  assert.deepEqual(await page.locator("article strong").allTextContents(),[result.vehicle.total,result.compare.total]);
  assert((await page.innerText("#legsHint")).includes("150.000"));
  await page.click("#copy");
  assert(await page.evaluate(()=>window.report.includes("12.5 + 8 + 129.5")));
  if(locale==="zh-TW"&&engine===chromium&&process.env.LEGS_SHOT)await page.screenshot({path:process.env.LEGS_SHOT,fullPage:true});
  for(const bad of ["1++2","2+0","999999999+1","1.0001+1",Array(33).fill("1").join("+")]){
   await page.fill("#km",bad);
   assert(await page.isDisabled("#copy")&&await page.isHidden("#legsHint"));
  }
  await page.fill("#km","150");
  await page.check("#meter");
  assert(await page.isHidden("#round")&&await page.isHidden("#km")&&await page.isDisabled("#copy"));
  await page.fill("#startKm","12101.125");
  await page.fill("#endKm","12101.124");
  assert(await page.isDisabled("#copy"));
  assert.equal(await page.getAttribute("#endKm","aria-invalid"),"true");
  await page.fill("#endKm","12401.125");
  assert.deepEqual(await page.locator("article strong").allTextContents(),[result.vehicle.total,result.compare.total]);
  await page.click("#copy");
  assert(await page.evaluate(()=>window.report.includes("12101.125 → 12401.125 km")));
  if(locale==="zh-TW"&&engine===chromium&&process.env.METER_SHOT)await page.screenshot({path:process.env.METER_SHOT,fullPage:true});
  await page.setViewportSize({width:340,height:650});
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await page.fill("#startKm","0");
  await page.fill("#endKm","0.001");
  assert((await page.textContent("#summary")).startsWith("0.001 km"));
  await page.uncheck("#meter");
  assert(await page.isChecked("#round"));
  assert.equal(await page.inputValue("#km"),"150");
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  assert(await page.isHidden("#a .loss"));
  await page.fill("#b .loss","100");
  assert(await page.isDisabled("#copy"));
  await page.fill("#b .loss","10");
  assert.equal(await page.textContent("article:last-child strong"),charged.compare.total);
  await page.selectOption("#b select","km_per_kwh");
  await page.fill("#b .rate","6.25");
  assert.equal(await page.textContent("article:last-child strong"),charged.compare.total);
  await page.click("#copy");
  assert(await page.evaluate(()=>window.report.includes("53.333 kWh")&&window.report.includes("5.333 kWh")&&window.report.includes("112.23")));
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await page.selectOption("#b select","km_per_l");
  assert(await page.isHidden("#b .loss"));
  assert.equal(await page.textContent("article:last-child strong"),result.compare.total);
  await page.click("#example");
  assert.equal(await page.inputValue("#b .loss"),"");
  assert.equal(await page.inputValue("#startKm"),"");
  await page.check("#meter");
  await page.fill("#startKm","12101.125");
  await page.fill("#endKm","12401.125");
  await page.check("#rent");
  await page.fill("#b .days","2");
  assert(await page.isDisabled("#copy"));
  await page.fill("#b .daily","800");
  assert.equal(await page.textContent("article:last-child strong"),"1910.00");
  await page.fill("#b .allowance","100");
  assert(await page.isDisabled("#copy"));
  await page.fill("#b .excess","3.5");
  assert.deepEqual(await page.locator("article strong").allTextContents(),[result.vehicle.total,priced.compare.total]);
  assert((await page.textContent("#summary")).includes(priced.difference));
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await page.click("#copy");
  assert(await page.evaluate(()=>window.report.includes("350.00")&&window.report.includes("753.34")&&window.report.includes("100.000 km")));
  await page.uncheck("#rent");
  assert.equal(await page.textContent("article:last-child strong"),result.compare.total);
  await page.check("#rent");
  assert.equal(await page.textContent("article:last-child strong"),priced.compare.total);
  await page.uncheck("#rent");
  await page.fill("#b .rate","0");assert(await page.isDisabled("#copy"));
  await page.uncheck("#compare");assert.equal(await page.locator("article").count(),1);
  await page.uncheck("#meter");await page.uncheck("#round");await page.selectOption("#a select","l_per_100km");
  assert.equal(await page.textContent("article strong"),"637.00");
  await page.click("#reset");assert(await page.isDisabled("#copy"));
  assert(!await page.isChecked("#transit"));
  assert.equal(await page.inputValue("#fare"),"");
  assert.equal(await page.inputValue("#transfer"),"");
  assert.deepEqual(errors,[]);await page.close();
  console.log(engine.name(),locale,"通過");
 }}finally{await b.close()}
}})().catch(e=>{console.error(e);process.exitCode=1});
