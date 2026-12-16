const assert=require("node:assert/strict"),{execFileSync,spawnSync}=require("node:child_process");
const {chromium,webkit}=require("playwright");
const bin=process.argv[2];
function run(args,input){return execFileSync(bin,args,{input,encoding:"utf8",maxBuffer:32*1024*1024})}
const pkg=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="utilities.unit-price").package);
const req={items:[{name:"A",price:"55",quantity:"500",unit:"g"},{name:"B",price:"140",quantity:"1.5",unit:"kg",discount:"10"}],target:"900"};
const args={request:JSON.stringify(req)},name="compare_unit_prices";
const result=JSON.parse(run(["--unit-price","-"],args.request));
assert.deepEqual(result.items.map(a=>[a.name,a.price,a.quantity,a.unit_price,a.best_unit,a.order]),[
 ["B","126.00","1500","8.4000",true,{cost:"126.00",bundles:1,extra:"600",best:false}],
 ["A","55.00","500","11.0000",false,{cost:"110.00",bundles:2,extra:"100",best:true}]]);
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify(args)])),result);
const query=JSON.parse(run(["--find-tools","app:單價比較","--json"]));
assert(query.matches.some(x=>x.tool.name===name));
for(const deferred of [false,true]){
 const params={name,arguments:args};
 const msgs=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"},{method:"tools/call",id:2,params:deferred?{name:"agenticos.call",arguments:params}:params}];
 const reply=run(["--mcp","--allow",name,...(deferred?["--defer-tools"]:[])],msgs.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n");
 assert.deepEqual(JSON.parse(reply.trim().split("\n").pop()).result.structuredContent,result);
}
for(const [unit,first,other,second,expected] of [["cm","50","m","1","2.0000"],["ml","500","L","1","0.2000"],["pcs","1","pcs","2","1.0000"]]){
 const tsv="A\t2\t"+first+"\t"+unit+"\t2\nB\t4\t"+second+"\t"+other+"\t1\t50";
 const tie=JSON.parse(run(["--unit-price"],tsv));
 assert(tie.items.every(x=>x.best_unit&&x.unit_price===expected));assert.equal(tie.items[0].name,"A");
}
for(const bad of ["A\t1\t1\tkg\nB\t2\t1\tL","A\t1\t0\tg\nB\t1\t1\tg","A\t1\t1.5\tpcs\nB\t1\t2\tpcs",args.request.replace('"10"','"101"'),args.request.replace('"900"','"-1"')])
 assert.notEqual(spawnSync(bin,["--unit-price",bad]).status,0);
(async()=>{for(const engine of [chromium,webkit]){
 const b=await engine.launch(engine===webkit?{executablePath:process.env.WEBKIT_BIN}:{});
 try{for(const locale of ["zh-TW","en","ja","ko"]){
  const page=await b.newPage({locale,viewport:{width:800,height:600}});
  page.setDefaultTimeout(3000);
  const errors=[];page.on("pageerror",e=>errors.push(e.message));
  await page.route("**/*",route=>route.fulfill(route.request().url().endsWith("/app.js")?{body:pkg.view.script,contentType:"text/javascript; charset=utf-8"}:{body:pkg.view.html,contentType:"text/html; charset=utf-8"}));
  await page.goto("https://price.test/");
  await page.click("#example");
  assert.deepEqual((await page.locator("tbody tr").first().locator("td").allTextContents()),["126.00","1500","8.4000","1","126.00","600"]);
  assert.equal(await page.locator("tbody tr").last().locator(".winner").textContent(),"110.00");
  if(locale==="zh-TW"&&process.env.SHOT&&engine===chromium)await page.screenshot({path:process.env.SHOT});
  await page.setViewportSize({width:340,height:650});
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await page.click("summary");await page.fill("#paste","A\t20\t1\tg\nB\t80\t2\tL");await page.click("#apply");
  assert(await page.isVisible("#importError"));assert.equal(await page.inputValue("#target"),"900");
  await page.fill("#paste","=X\t20\t500\tml\t2\nB\t45\t2\tL\t1\t10");await page.click("#apply");
  assert.deepEqual(await page.locator("tbody tr").first().locator("td").allTextContents(),["20.00","1000","2.0000"]);
  await page.evaluate(()=>Object.defineProperty(window,"webkit",{configurable:true,value:{messageHandlers:{documentEditor:{postMessage(text){window.report=text;return "OK"}}}}}));
  await page.click("#copy");assert((await page.evaluate(()=>window.report)).includes("\n'=X\t20.00"));
  await page.click("#add");assert(!await page.isVisible("#results"));await page.locator(".remove").last().click();assert(await page.isVisible("#results"));
  await page.click("#reset");assert(!await page.isVisible("#results"));assert.deepEqual(errors,[]);
  await page.close();
 }}finally{await b.close()}
 console.log(engine.name(),"四語系、桌面、窄視窗、匯入及剪貼簿通過");
}})().catch(e=>{console.error(e);process.exitCode=1});
