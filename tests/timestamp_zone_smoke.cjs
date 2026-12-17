// 直接比對內建畫面、CLI 與 MCP 在夏令時間切換、負時間戳及非整點時差的輸出。
const assert=require("node:assert/strict"),{execFileSync,spawnSync}=require("node:child_process");
const {chromium,webkit}=require("playwright");
const bin=process.argv[2],name="timestamp_zoned";
const run=(args,input)=>execFileSync(bin,args,{encoding:"utf8",input,maxBuffer:32*1024*1024});
const view=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(x=>x.id==="development.timestamp").package).view;
const cases=[
 ["ns","-1","Asia/Taipei","1970-01-01T07:59:59.999999999+08:00"],
 ["s","0","Asia/Kolkata","1970-01-01T05:30:00.000+05:30"],
 ["rfc3339","2024-03-10T06:59:59Z","America/New_York","2024-03-10T01:59:59.000-05:00"],
 ["rfc3339","2024-03-10T07:00:00Z","America/New_York","2024-03-10T03:00:00.000-04:00"],
 ["rfc3339","2024-11-03T05:30:00Z","America/New_York","2024-11-03T01:30:00.000-04:00"],
 ["rfc3339","2024-11-03T06:30:00Z","America/New_York","2024-11-03T01:30:00.000-05:00"],
 ["iso_week","2020-W53-5","Asia/Kathmandu","2021-01-01T05:45:00.000+05:45"]
];
const calls=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"}];
for(const [from,text,zone,expected] of cases){
 const args={from,text,zone};
 assert.equal(JSON.parse(run(["--local-tool",name,JSON.stringify(args)])).local,expected);
 calls.push({id:calls.length,method:"tools/call",params:{name,arguments:args}});
}
assert.equal(spawnSync(bin,["--local-tool",name,JSON.stringify({text:"0",from:"s",zone:"Bogus/City"})]).status,1);
const replies=run(["--mcp","--allow",name],calls.map(c=>JSON.stringify({jsonrpc:"2.0",...c})).join("\n")+"\n");
for(const line of replies.trim().split("\n").map(s=>JSON.parse(s)).filter(x=>x.id>=2))
 assert.equal(line.result.structuredContent.local,cases[line.id-2][3]);
assert.equal(replies.trim().split("\n").length,cases.length+1);
(async()=>{
 for(const engine of [chromium,webkit]){
 const browser=await engine.launch(engine===webkit?{executablePath:process.env.OFFICE_WEBKIT_PATH}:{});
 try{
 for(const locale of ["zh-TW","en","ja","ko"]){
 const page=await browser.newPage({locale,viewport:{width:350,height:680},timezoneId:"UTC"});
 page.setDefaultTimeout(3000);
 await page.setContent(view.html.replace('<script defer src="/app.js"></script>',""));
 await page.addScriptTag({content:view.script});
 for(const [from,text,zone,expected] of cases){
  await page.selectOption("section select:first-child",{index:{s:0,ns:6,rfc3339:2,iso_week:3}[from]});
  await page.fill("#input",text);
  await page.selectOption("#zone",zone);
  assert.equal(await page.locator("dd").nth(1).textContent(),expected);
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
 }
 if(locale==="zh-TW"&&engine===chromium&&process.env.SHOT){
  await page.setViewportSize({width:640,height:540});
  await page.selectOption("#zone","Asia/Taipei");
  await page.screenshot({path:process.env.SHOT,fullPage:true});
 }
 await page.close();
 }
 }finally{await browser.close()}
 console.log(engine.name(),"時間戳時區轉換、日光節約時間、四語系與窄螢幕通過");
 }
})().catch(e=>{console.error(e);process.exitCode=1});
