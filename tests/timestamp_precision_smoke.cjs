"use strict";
const assert=require("node:assert/strict");
const {execFileSync,spawnSync}=require("node:child_process");
const {chromium,webkit}=require("playwright");
const binary=process.argv[2],name="timestamp_convert";
const run=(args,input)=>execFileSync(binary,args,{encoding:"utf8",input,maxBuffer:32*1024*1024});
const app=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(x=>x.id==="development.timestamp").package);
const formats={ns:6,us:5,rfc3339:2};
const samples=[
  ["ns","-1","1969-12-31T23:59:59.999999999Z","-0.000000001","-0.000001","-0.001","-1"],
  ["ns","0","1970-01-01T00:00:00.000000000Z","0","0","0","0"],
  ["us","-1000001","1969-12-31T23:59:58.999999000Z","-1.000001","-1000.001","-1000001","-1000001000"],
  ["ns","253402300799999999999","9999-12-31T23:59:59.999999999Z","253402300799.999999999","253402300799999.999999","253402300799999999.999","253402300799999999999"],
  ["us","-62135596800000000","0001-01-01T00:00:00.000000000Z","-62135596800","-62135596800000","-62135596800000000","-62135596800000000000"],
  ["rfc3339","2026-01-01T00:00:00.123456789+08:00","2025-12-31T16:00:00.123456789Z","1767196800.123456789","1767196800123.456789","1767196800123456.789","1767196800123456789"]
];
const invalid=[["ns","-62135596800000000001"],["ns","253402300800000000000"],["us","1.2"],["ns","1e9"],["rfc3339","2024-01-01T00:00:00.0000000001Z"]];
const values=samples.map(([from,text,...expected])=>{
  const v=JSON.parse(run(["--local-tool",name,JSON.stringify({from,text})]));
  assert.deepEqual([v.utc,v.seconds,v.milliseconds,v.microseconds,v.nanoseconds],expected);
  return v;
});
for(const [from,text] of invalid)assert.equal(spawnSync(binary,["--local-tool",name,JSON.stringify({from,text})]).status,1);
for(const deferred of [false,true]){
  const calls=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"}];
  samples.forEach(([from,text],i)=>{
    const call={name,arguments:{from,text}};
    calls.push({id:i+2,method:"tools/call",params:deferred?{name:"agenticos.call",arguments:call}:call});
  });
  const raw=run(["--mcp","--allow",name,...deferred?["--defer-tools"]:[]],calls.map(c=>JSON.stringify({jsonrpc:"2.0",...c})).join("\n")+"\n");
  const replies=raw.trim().split("\n").map(s=>JSON.parse(s)).filter(x=>x.id>=2).sort((a,b)=>a.id-b.id);
  assert.deepEqual(replies.map(x=>x.result.structuredContent),values);
}
(async()=>{
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch(engine===webkit?{executablePath:process.env.OFFICE_WEBKIT_PATH}:{});
    try{
      for(const locale of ["zh-TW","en","ja","ko"]){
        const page=await browser.newPage({locale,viewport:{width:350,height:630}});
        page.setDefaultTimeout(3000);
        await page.setContent(app.view.html.replace('<script defer src="/app.js"></script>',""));
        await page.addScriptTag({content:app.view.script});
        for(const [i,[from,text]] of samples.entries()){
          await page.selectOption("select",{index:formats[from]});
          await page.fill("#input",text);
          const v=values[i];
          assert.deepEqual(await page.locator("dd").allTextContents(),[v.utc,v.seconds,v.milliseconds,v.microseconds,v.nanoseconds,v.iso_week,v.ordinal]);
          assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        }
        if(locale==="zh-TW"&&process.env.SHOT&&engine===chromium){
          await page.setViewportSize({width:640,height:720});
          await page.screenshot({path:process.env.SHOT,fullPage:true});
        }
        for(const [from,text] of invalid){
          await page.selectOption("select",{index:formats[from]});
          await page.fill("#input",text);
          assert.equal(await page.locator("dd").count(),0);
          assert(await page.isDisabled("#copy"));
        }
        await page.close();
      }
    }finally{await browser.close()}
    console.log(engine.name(),"四語微秒、奈秒、時區、負時間戳與精度界線通過");
  }
})().catch(e=>{console.error(e);process.exitCode=1});
