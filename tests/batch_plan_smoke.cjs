"use strict";
const assert=require("node:assert/strict");
const {spawnSync}=require("node:child_process");
const binary=process.argv[2]||"target/debug/agenticos";
function run(args,data="",invalid=false){
 const r=spawnSync(binary,args,{input:data,encoding:"utf8",maxBuffer:32*1024*1024});
 assert.equal(r.status===0,!invalid,r.stderr);
 return r.stdout;
}
const name="batch_plan";
const request={capacity:12,reserve:2,items:[4,4,6,6,11].map(size=>({name:"同名",size}))};
const calc=req=>JSON.parse(run(["--batch-plan"],JSON.stringify(req)));
assert.equal(calc(request).count,3);
request.strategy="compact";
const output=calc(request);
assert.equal(output.count,2);
assert.equal(output.complete,false);
assert.deepEqual(output.oversized.map(r=>r.index),[4]);
assert.deepEqual(output.batches.map(b=>b.items.map(r=>r.index)),[[2,0],[3,1]]);
for(const change of [{strategy:"bad"},{capacity:2},{items:[]},{items:[{name:"A",size:0}]},{items:Array(257).fill(request.items[0])}]){
 run(["--batch-plan"],JSON.stringify({...request,...change}),true);
}
const args={request:JSON.stringify(request)};
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify(args)])),output);
const flow={calls:[{name,arguments:args}],outputs:{n:{from:0,pointer:"/count"}}};
assert.deepEqual(JSON.parse(run(["--local-tool","--calculate-flow"],JSON.stringify(flow))).result,{n:2});
for(const mode of ["direct","desktop","deferred"]){
 const call={name,arguments:args};
 const wire=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"},
 {id:2,method:"tools/call",params:mode==="deferred"?{name:"agenticos.call",arguments:call}:call}];
 const replies=run(mode==="desktop"?["--mcp","--desktop-agent"]:["--mcp","--allow",name,...(mode==="deferred"?["--defer-tools"]:[])],
 wire.map(r=>JSON.stringify({jsonrpc:"2.0",...r})).join("\n")+"\n").trim().split("\n").map(JSON.parse);
 assert.deepEqual(replies.find(r=>r.id===2).result.structuredContent,output);
}
const usage={context_window:100,reserve_output:20,records:[
 {params:{tokenUsage:{last:{inputTokens:80,cachedInputTokens:50,outputTokens:5},total:{inputTokens:999}}}},
 {usage:{prompt_tokens:70,completion_tokens:35}},{input_tokens:90,output_tokens:1}]};
assert.deepEqual(JSON.parse(run(["--usage-report"],JSON.stringify(usage))).context,
 {window:100,reserve_output:20,peak_required:110,minimum_remaining:-10,exceeded:[1,2]});
run(["--usage-report"],JSON.stringify({...usage,reserve_output:100}),true);
const mixed={context_window:"auto",reserve_output:20,records:usage.records.slice(0,2)};
run(["--usage-report"],JSON.stringify(mixed),true);
mixed.records[0].params.tokenUsage.modelContextWindow=88;
mixed.records[1].context_size=130;
const context={window:"auto",reserve_output:20,peak_required:105,minimum_remaining:-12,exceeded:[0]};
assert.deepEqual(JSON.parse(run(["--usage-report"],JSON.stringify(mixed))).context,context);
const messages=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"},
 {id:2,method:"tools/call",params:{name:"usage_report",arguments:{request:JSON.stringify(mixed)}}}];
const reply=run(["--mcp","--desktop-agent"],messages.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n");
assert.deepEqual(JSON.parse(reply.trim().split("\n").at(-1)).result.structuredContent.context,context);
const apps=JSON.parse(run(["--bundled-apps-json"]));
const ids=["office.agenda","utilities.backup-volumes","utilities.packing","development.context-plan"];
for(const id of ids)assert.ok(JSON.parse(run(["--find-tools","app:"+id,"--json"])).matches.some(m=>m.tool.name===name));
console.log("CLI、MCP、工作流程與用量檢查通過");
(async()=>{
 for(const engine of ["chromium","webkit"]){
 const browser=await require("playwright")[engine].launch({executablePath:process.env[engine.toUpperCase()+"_PATH"]});
 try{
 for(const [i,id] of ids.entries()){
 const app=JSON.parse(apps.find(x=>x.id===id).package);
 const locale=["zh-TW","en","ja","ko"][i];
 const page=await browser.newPage({locale,viewport:{width:i%2?360:800,height:650}});
 await page.route("**/*",route=>{
 const js=route.request().url().endsWith("app.js");
 return route.fulfill({body:js?app.view.script:app.view.html,contentType:js?"text/javascript":"text/html; charset=utf-8"});
 });
 await page.addInitScript(()=>Object.defineProperty(navigator,"clipboard",{value:{writeText:s=>window.copied=s}}));
 await page.goto("https://plan.test/");
 assert.equal(await page.title(),app.name[locale]);
 assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),true);
 assert.ok(await page.locator("article").count());
 await page.fill("#capacity","12");await page.fill("#reserve","2");
 await page.fill("label textarea",request.items.map(r=>r.name+" "+r.size).join("\n"),{strict:true});
 await page.selectOption("select","compact");
 await page.click("#copy");
 assert.deepEqual(JSON.parse(await page.evaluate(()=>window.copied)),output);
 await page.fill("#reserve","12");
 assert.ok(await page.isDisabled("#copy"));
 await page.click("#reset");
 assert.ok(await page.isEnabled("#copy"));
 await page.close();
 }
 }finally{await browser.close();}
 console.log(engine+" 介面通過");
 }
})().catch(e=>{console.error(e);process.exitCode=1;});
