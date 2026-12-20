"use strict";
const {spawnSync}=require("node:child_process");
const assert=require("node:assert/strict");
const binary=process.argv[2]||"target/debug/agenticos";
function call(args,input){
  const r=spawnSync(binary,args,{input,encoding:"utf8",maxBuffer:32*1024*1024});
  assert.equal(r.status,0,r.stderr);
  return r.stdout;
}
const id="office.break-even",name="break_even";
const app=JSON.parse(JSON.parse(call(["--bundled-apps-json"])).find(a=>a.id===id).package);
for(const q of ["app:"+id,...Object.values(app.name),"目標利潤","contribution margin"]){
  assert.equal(JSON.parse(call(["--find-tools",q,"--limit","1","--json"])).matches[0]?.tool.name,name,q);
}
const cases=[
  ["30000","250","150","420","20000"],
  ["1.01","0.3","0.2","10","0.19"],
  ["0","1","2","3","0"],
  ["1","2","2","0","10"],
  ["9999999.99","0.01","0","1000000","9999999.99"],
  ["9999999.99","9999999.99","0.01","1000000","0"],
  ["0","0","0","0","0"]
].map(([fixed,price,variable,units,target])=>({fixed,price,variable,units,target}));
const expected=cases.map(args=>{
  const output=JSON.parse(call(["--break-even",...Object.values(args)]));
  assert.deepEqual(JSON.parse(call(["--local-tool",name,JSON.stringify(args)])),output);
  assert.equal(output.revenue_cents-output.cost_cents,output.profit_cents);
  assert.equal(output.target_met,output.profit_cents>=output.target_cents);
  return output;
});
assert.deepEqual(expected.map(v=>v.break_even_units),[300,11,0,null,999999999,2,0]);
assert.deepEqual(expected.map(v=>v.target_units),[500,12,0,null,1999999998,2,0]);
assert.deepEqual(expected.slice(0,4).map(v=>v.profit_cents),[1200000,-1,-300,-100]);
const plan={calls:[{name,arguments:cases[0]}],outputs:{minimum:{from:0,pointer:"/break_even_units"}}};
assert.deepEqual(JSON.parse(call(["--local-tool","--calculate-flow"],JSON.stringify(plan))).result,{minimum:300});
const invalid=[{price:"1."},{target:"-1"},{units:"2.5"},{fixed:"1e4"},{variable:"0.001"},{units:"1000001"},{price:"10000000"}];
for(const mode of ["direct","deferred","desktop"]){
  const deferred=mode==="deferred";
  const requests=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"}];
  for(const [i,args] of [...cases,...invalid.map(x=>({...cases[0],...x}))].entries()){
    const params={name,arguments:args};
    requests.push({id:i+2,method:"tools/call",params:deferred?{name:"agenticos.call",arguments:params}:params});
  }
  const responses=call(mode==="desktop"?["--mcp","--desktop-agent"]:["--mcp","--allow",name,...(deferred?["--defer-tools"]:[])],
    requests.map(r=>JSON.stringify({jsonrpc:"2.0",...r})).join("\n")+"\n").trim().split("\n").map(JSON.parse);
  for(const [i,r] of requests.slice(2).entries()){
    const result=responses.find(x=>x.id===r.id).result;
    if(i<cases.length)assert.deepEqual(result.structuredContent,expected[i]);else assert.ok(result.isError);
  }
}
console.log("損益試算、工具搜尋、CLI、一般、按需與桌面 MCP 通過");
(async()=>{
  const {chromium,webkit}=require("playwright");
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch(engine===webkit && process.env.WEBKIT_PATH?{executablePath:process.env.WEBKIT_PATH}:{});
    try{
      for(const [locale,width] of [["zh-TW",800],["en",360],["ja",375],["ko",560]]){
        const page=await browser.newPage({locale,viewport:{width,height:600}});
        await page.addInitScript(()=>Object.defineProperty(navigator,"clipboard",{value:{writeText:s=>window.copied=s}}));
        await page.route("**/*",route=>{
          const js=route.request().url().endsWith("/app.js");
          return route.fulfill({body:js?app.view.script:app.view.html,contentType:js?"text/javascript; charset=utf-8":"text/html; charset=utf-8"});
        });
        await page.goto("https://profit.test/");
        assert.equal(await page.title(),app.name[locale]);
        assert.equal(await page.locator("h1").textContent(),app.name[locale]);
        assert.equal(await page.textContent("#threshold"),"300");
        if(locale==="zh-TW" && process.env.MARGIN_SCREEN && engine===webkit)
          await page.screenshot({path:process.env.MARGIN_SCREEN});
        await page.click("#atTarget");
        assert.equal(await page.inputValue("#units"),"500");
        await page.click("#atBreak");
        assert.equal(await page.textContent("#profit"),"0");
        for(const [i,args] of cases.entries()){
          const out=await page.evaluate(args=>{
            for(const [key,value] of Object.entries(args))document.getElementById(key).value=value;
            document.getElementById("units").dispatchEvent(new Event("input",{bubbles:true}));
            document.getElementById("copy").click();
            return JSON.parse(window.copied);
          },args);
          assert.deepEqual(out,expected[i]);
          assert.equal(await page.isDisabled("#atTarget"),out.target_units===null||out.target_units>1000000);
          assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        }
        for(const item of invalid){
          await page.click("#reset");
          const [[key,value]]=Object.entries(item);
          await page.fill("#"+key,value);
          assert.ok(await page.isDisabled("#copy"));
          assert.ok(await page.isHidden("#result"));
        }
        await page.close();
      }
      console.log(engine.name(),"四語介面與 CLI 試算一致");
    }finally{await browser.close()}
  }
})().catch(e=>{console.error(e);process.exitCode=1});
