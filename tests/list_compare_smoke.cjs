const assert=require("node:assert/strict"),{execFileSync,spawnSync}=require("node:child_process");
const {chromium,webkit}=require("playwright");
const bin=process.argv[2];
function run(args,input){return execFileSync(bin,args,{input,encoding:"utf8",maxBuffer:32*1024*1024})}
const pkg=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="office.list-compare").package);
const req={left:"id\tname\n1\t甲\n2\t甲\n3\tB",right:"甲\nb\nc",left_header:true,left_column:2,ignore_case:true};
const name="compare_lists",args={request:JSON.stringify(req)};
const result=JSON.parse(run(["--compare-lists","-"],args.request));
assert.deepEqual(result.totals,[3,3]);
assert.equal(result.both,2);
assert.deepEqual(result.items[0].lines,[[2,3],[1]]);
assert.equal(result.different,2);
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify(args)])),result);
const query=JSON.parse(run(["--find-tools","app:清單核對","--json"]));
assert(query.matches.some(x=>x.tool.name===name));
for(const deferred of [false,true]){
 const params={name,arguments:args};
 const msgs=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"},{method:"tools/call",id:2,params:deferred?{name:"agenticos.call",arguments:params}:params}];
 const reply=run(["--mcp","--allow",name,...(deferred?["--defer-tools"]:[])],msgs.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n");
 assert.deepEqual(JSON.parse(reply.trim().split("\n").pop()).result.structuredContent,result);
}
(async()=>{for(const engine of [chromium,webkit]){
 const b=await engine.launch(engine===webkit?{executablePath:process.env.WEBKIT_BIN}:{});
 try{for(const locale of ["zh-TW","en","ja","ko"]){
  const page=await b.newPage({locale,viewport:{width:800,height:600}});
  page.setDefaultTimeout(3000);
  const errors=[];page.on("pageerror",e=>errors.push(e.message));
  await page.route("**/*",route=>route.fulfill(route.request().url().endsWith("/app.js")?{body:pkg.view.script,contentType:"text/javascript; charset=utf-8"}:{body:pkg.view.html,contentType:"text/html; charset=utf-8"}));
  await page.goto("https://compare.test/");
  await page.click('#demo');
  assert.equal(await page.locator('tbody tr').count(),4);
  await page.selectOption('#filter',{index:5});
  assert.equal(await page.locator('tbody th').innerText(),'B02');
  await page.click('#swap');
  assert.equal(await page.locator('tbody td').nth(1).innerText(),'2');
  await page.setViewportSize({width:350,height:540});
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  assert.deepEqual(errors,[]);
  await page.close();
 }}finally{await b.close();}
 console.log(engine.name(),'清單核對與四語介面通過');
}})().catch(e=>{console.error(e);process.exitCode=1});
