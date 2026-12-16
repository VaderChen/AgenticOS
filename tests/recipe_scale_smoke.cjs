const assert=require("node:assert/strict");
const {execFileSync,spawnSync}=require("node:child_process");
const {chromium,webkit}=require("playwright");
const [bin,output]=process.argv.slice(2);
const run=(args,input)=>execFileSync(bin,args,{input,encoding:"utf8",maxBuffer:32*1024*1024});
const name="recipe_scale",flag="--recipe-scale";
const data={from:2,to:3,items:[{name:"麵粉",amount:"1 1/2",unit:"杯"},{name:"水",amount:"0.125"},{name:"糖",amount:"2/3"},{name:"鹽"}]};
const args={request:JSON.stringify(data)};
const result=JSON.parse(run([flag,"-"],args.request));
assert.deepEqual(result.items.map(x=>x.scaled),["2 1/4","3/16","1",null]);
assert.equal(result.factor,"1 1/2");
assert.equal(result.items[0].unit,"杯");
assert.equal(JSON.parse(run([flag,JSON.stringify({from:999,to:1,items:Array(100).fill({name:"X",amount:"1/999"})})])).items[99].scaled,"1/998001");
for(const bad of [{from:0},{to:1000},{to:1.5},{items:[]},{items:Array(101).fill({name:"x"})},{items:[{name:" "}]},
 ...["0","1/0","1 3/2","1.1234","1/-3","2e3","-1"].map(amount=>({items:[{name:"x",amount}]}))]){
 assert.equal(spawnSync(bin,[flag,JSON.stringify({...data,...bad})]).status>0,true);
}
for(const query of ["app:utilities.recipe","食譜份量換算","recipe scaler","レシピの分量調整","레시피 분량 조절"])
 assert(JSON.parse(run(["--find-tools",query,"--json"])).matches.some(x=>x.tool.name===name),query);
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify(args)])),result);
assert(JSON.parse(run(["--find-tools","app:食譜份量換算","--json"])).matches.some(x=>x.tool.name===name));
for(const opts of [["--allow",name],["--allow",name,"--defer-tools"],["--desktop-agent"]]){
 const params={name,arguments:args};
 const msgs=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"},
 {id:2,method:"tools/call",params:opts.includes("--defer-tools")?{name:"agenticos.call",arguments:params}:params}];
 const reply=run(["--mcp",...opts],msgs.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n");
 assert.deepEqual(JSON.parse(reply.trim().split("\n").pop()).result.structuredContent,result);
}
console.log("CLI、份量邊界、工具探索與三種 MCP 模式通過");
const pkg=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="utilities.recipe").package);
(async()=>{
for(const engine of [chromium,webkit]){
 const browser=await engine.launch(engine===webkit&&process.env.WEBKIT_BIN?{executablePath:process.env.WEBKIT_BIN}:{});
 try{
 for(const locale of ["zh-TW","en","ja","ko"]){
  const page=await browser.newPage({locale,viewport:{width:780,height:600}});
  const errors=[];page.on("pageerror",e=>errors.push(e.message));page.setDefaultTimeout(3500);
  await page.route("**/*",r=>r.fulfill(r.request().url().endsWith("/app.js")?{body:pkg.view.script,contentType:"text/javascript; charset=utf-8"}:{body:pkg.view.html,contentType:"text/html; charset=utf-8"}));
  await page.addInitScript(()=>Object.defineProperty(navigator,"clipboard",{value:{writeText:async text=>window.copied=text}}));
  await page.goto("https://recipe.test/");
  assert.equal(await page.title(),["食譜份量換算","Recipe Scaler","レシピの分量調整","레시피 분량 조절"][["zh-TW","en","ja","ko"].indexOf(locale)]);
  assert.equal(await page.textContent("#factor"),"× "+result.factor);
  assert(await page.evaluate(()=>document.querySelector("#copy").getBoundingClientRect().bottom<=innerHeight),locale);
  if(output&&locale==="zh-TW"&&engine===chromium)await page.screenshot({path:output+"/desktop.png",fullPage:true});
  await page.click("#clear");await page.click("summary");
  await page.fill("#paste","A\t2\nB\t1/0");await page.click("#append");
  assert.equal(await page.locator(".row").count(),0);
  await page.fill("#paste","麵粉\t1 1/2\t杯\n水\t0.125\n糖\t2/3\n鹽");await page.click("#append");
  const out=page.locator(".row output");
  assert.deepEqual((await out.allTextContents()).slice(0,3),result.items.slice(0,3).map(x=>x.scaled));
  assert((await out.last().textContent()).length>0);
  await page.click("#swap");assert.equal(await out.first().textContent(),"1");
  await page.fill("#from","0");assert(await page.isDisabled("#copy"));
  await page.fill("#from","3");await page.locator(".row input").first().fill("=A1");
  await page.click("#copy");assert.match(await page.evaluate(()=>window.copied),/\n'=A1\t/);
  await page.setViewportSize({width:340,height:650});
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await page.click("#add");assert(await page.isDisabled("#copy"));
  await page.locator(".row button").last().click();assert(!(await page.isDisabled("#copy")));
  assert.deepEqual(errors,[]);await page.close();
 }
 console.log(engine.name(),"四語與窄視窗通過");
 }finally{await browser.close();}
}
})().catch(e=>{console.error(e);process.exitCode=1});
