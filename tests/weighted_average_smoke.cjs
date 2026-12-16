const assert=require("node:assert/strict");
const {execFileSync,spawnSync}=require("node:child_process");
const {chromium,webkit}=require("playwright");
const [bin,output]=process.argv.slice(2);
const run=(args,input)=>execFileSync(bin,args,{input,encoding:"utf8",maxBuffer:32*1024*1024});
const name="weighted_average", flag="--weighted-average";
const calc=(items,target)=>JSON.parse(run([flag,"-"],JSON.stringify({items,target})));
const items=[{name:"A",weight:"2",score:"0"},{name:"B",weight:"3"}];
const result=calc(items,"50");
assert.deepEqual([result.average,result.minimum,result.maximum,result.required_average,result.status],["0.00","0.00","60.00","83.34","pending"]);
assert.equal(calc(items,"60.01").status,"unreachable");
assert.equal(calc(items,"60").required_average,"100.00");
assert.equal(calc(items,"0").status,"secured");
const rounded=calc([{name:"a",weight:"1",score:"89.99"},{name:"b",weight:"2",score:"90"}],"90");
assert.equal(rounded.average,"90.00");
assert.equal(rounded.status,"unreachable");
assert.equal(calc([{name:"x",weight:"0.01"}],"42").average,null);
assert.deepEqual(JSON.parse(run([flag],"A\t2\t0\r\nB\t3\t\r\n")),calc(items));
for(const bad of ["A\t-1","A\t1\t100.01","A\t0","A\t1e2","A\t1.123","A\t1\t1\tx","A\t1\n".repeat(101)]){
 assert.notEqual(spawnSync(bin,[flag,bad]).status,0);
}
const args={request:JSON.stringify({items,target:"50"})};
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify(args)])),result);
assert(JSON.parse(run(["--find-tools","app:加權平均","--json"])).matches.some(x=>x.tool.name===name));
for(const opts of [["--allow",name],["--allow",name,"--defer-tools"],["--desktop-agent"]]){
 const params={name,arguments:args};
 const msgs=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"},
 {id:2,method:"tools/call",params:opts.includes("--defer-tools")?{name:"agenticos.call",arguments:params}:params}];
 const reply=run(["--mcp",...opts],msgs.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n");
 assert.deepEqual(JSON.parse(reply.trim().split("\n").pop()).result.structuredContent,result);
}
console.log("CLI、試算表匯入、目標邊界、工具探索與三種 MCP 模式通過");
const pkg=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="office.weighted-average").package);
(async()=>{
for(const engine of [chromium,webkit]){
 const browser=await engine.launch(engine===webkit&&process.env.WEBKIT_BIN?{executablePath:process.env.WEBKIT_BIN}:{});
 try{
 for(const locale of ["zh-TW","en","ja","ko"]){
  const page=await browser.newPage({locale,viewport:{width:820,height:620}});
  const errors=[];page.on("pageerror",e=>errors.push(e.message));page.setDefaultTimeout(3500);
  await page.route("**/*",r=>r.fulfill(r.request().url().endsWith("/app.js")?{body:pkg.view.script,contentType:"text/javascript; charset=utf-8"}:{body:pkg.view.html,contentType:"text/html; charset=utf-8"}));
  await page.goto("https://weighted.test/");
  await page.click("#example");
  assert.equal(await page.textContent("#average"),"81.60");
  assert.match(await page.textContent("#required"),/78\.40$/);
  if(output&&locale==="zh-TW"&&engine===chromium)await page.screenshot({path:output+"/desktop.png"});
  await page.click("summary");
  await page.fill("#tsv","bad\t0\t85");await page.click("#replace");
  assert.equal(await page.locator(".row").count(),3);
  await page.fill("#target","50");
  await page.fill("#tsv","A\t2\t0\nB\t3");await page.click("#replace");
  assert.equal(await page.textContent("#average"),result.average);
  assert((await page.textContent("#required")).endsWith(result.required_average));
  await page.setViewportSize({width:340,height:650});
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await page.click("#add");assert.equal(await page.locator(".row").count(),3);
  await page.locator(".remove").last().click();
  assert(await page.evaluate(()=>document.activeElement===document.querySelector(".row:last-child input")));
  await page.fill("#target","101");assert(await page.isDisabled("#copy"));
  await page.fill("#target","60");assert(!(await page.isDisabled("#copy")));
  assert.deepEqual(errors,[]);await page.close();
 }
 console.log(engine.name(),"四語與窄視窗通過");
 }finally{await browser.close();}
}
})().catch(e=>{console.error(e);process.exitCode=1});
