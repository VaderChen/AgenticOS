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
for(const mode of [["--allow",name],["--allow",name,"--defer-tools"],["--desktop-agent"]]){
 const params={name,arguments:args};
 const msgs=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"},{method:"tools/call",id:2,params:mode.includes("--defer-tools")?{name:"agenticos.call",arguments:params}:params}];
 const reply=run(["--mcp",...mode],msgs.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n");
 assert.deepEqual(JSON.parse(reply.trim().split("\n").pop()).result.structuredContent,result);
}
const quote=trip=>JSON.parse(run(["--trip-cost",JSON.stringify(trip)]));
const one={km:"1",vehicle:{unit:"l_per_100km",rate:"0.05",price:"10"}};
assert.equal(quote(one).vehicle.total,"0.01");
assert.equal(quote({...req,compare:req.vehicle}).cheaper,"tie");
assert.equal(quote({...req,round_trip:false}).vehicle.total,"463.75");
for(const bad of [{km:"0"},{people:0},{people:100},{parking:"1.001"},{tolls:"-1"},{km:"1e6"},{vehicle:{...req.vehicle,rate:"0"}},{compare:{...req.compare,unit:"km"}}])
 assert.notEqual(spawnSync(bin,["--trip-cost",JSON.stringify({...req,...bad})]).status,0);
(async()=>{for(const engine of [chromium,webkit]){
 const b=await engine.launch();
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
  await page.setViewportSize({width:340,height:650});
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await page.fill("#b .rate","0");assert(await page.isDisabled("#copy"));
  await page.uncheck("#compare");assert.equal(await page.locator("article").count(),1);
  await page.uncheck("#round");await page.selectOption("#a select","l_per_100km");
  assert.equal(await page.textContent("article strong"),"637.00");
  await page.click("#reset");assert(await page.isDisabled("#copy"));
  assert.deepEqual(errors,[]);await page.close();
  console.log(engine.name(),locale,"通過");
 }}finally{await b.close()}
}})().catch(e=>{console.error(e);process.exitCode=1});
