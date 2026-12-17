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
const pantry={from:2,to:3,items:[
 {name:"麵粉",unit:"杯",amount:"1 1/2",stock:"2"},
 {name:"牛奶",unit:"杯",amount:"3/4",stock:"1/2"},
 {name:"雞蛋",unit:"顆",amount:"2",stock:"4"},{name:"鹽"}]};
const stockResult=JSON.parse(run([flag,JSON.stringify(pantry)]));
assert.equal(stockResult.max_servings,1);
assert.deepEqual(stockResult.shopping,[{name:"麵粉",unit:"杯",amount:"1/4"},{name:"牛奶",unit:"杯",amount:"5/8"}]);
assert.equal(stockResult.items[2].buy,"0");
assert(!("shopping" in result));
for(const query of ["食材採買預算","recipe shopping budget","食材の購入費","식재료 구매 비용","食材採買包數","recipe pack count","食材の購入袋数","식재료 구매 봉지 수","食材採買清單","recipe shopping list","食材の買い物リスト","식재료 구매 목록"])
 assert.equal(JSON.parse(run(["--find-tools",query,"--limit","1","--json"])).matches[0]?.tool.name,name,query);
for(const stock of ["1/0","-1","0.0001","1000000"])
 assert.notEqual(spawnSync(bin,[flag,JSON.stringify({from:1,to:1,items:[{name:"a",amount:"1",stock}]})]).status,0);
assert.equal(JSON.parse(run([flag,JSON.stringify({from:999,to:1,items:[{name:"a",amount:"0.001",stock:"999999.999"}]})])).max_servings,998999999001);
const packs={from:2,to:3,items:pantry.items.map((x,i)=>({...x,pack_size:["1/4","1/2","6"][i]}))};
const packArgs={request:JSON.stringify(packs)};
const packed=JSON.parse(run([flag,packArgs.request]));
assert.deepEqual(packed.items.map(i=>i.packs),[1,2,0,undefined]);
assert.deepEqual(packed.shopping,stockResult.shopping.map((item,i)=>({...item,pack_size:packs.items[i].pack_size,packs:i+1})));
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify(packArgs)])),packed);
for(const [amount,pack_size] of [["","2"],["1","0"],["1","1/0"],["1","-1"]])
 assert.notEqual(spawnSync(bin,[flag,JSON.stringify({from:1,to:1,items:[{name:"a",amount,pack_size}]})]).status,0);
const single=(amount,pack_size)=>JSON.parse(run([flag,JSON.stringify({from:1,to:999,items:[{name:"a",amount,pack_size}]})])).shopping[0].packs;
assert.equal(single("999999.999","1/999"),998001000000-998);
assert.equal(single("0.001","0.998"),2);
const priced={...packs,items:packs.items.map((item,i)=>({...item,pack_price:["12.30","0.99","35"][i]}))};
const priceArgs={request:JSON.stringify(priced)};
const costs=JSON.parse(run([flag,priceArgs.request]));
assert.deepEqual(costs.items.map(i=>i.cost),["12.30","1.98","0.00",undefined]);
assert.deepEqual(costs.shopping.map(i=>i.cost),["12.30","1.98"]);
assert.deepEqual(costs.budget,{subtotal:"14.28",total:"14.28",unpriced:0});
assert(!("budget" in packed));
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify(priceArgs)])),costs);
const partial={...priced,items:[priced.items[0],pantry.items[1],packs.items[2],priced.items[3]]};
assert.deepEqual(JSON.parse(run([flag,JSON.stringify(partial)])).budget,{subtotal:"12.30",total:null,unpriced:1});
for(const pack_price of ["0.001","-1","1e2","1000000000","1/2","",0]){
 assert.notEqual(spawnSync(bin,[flag,JSON.stringify({from:1,to:1,items:[{name:"x",amount:"1",pack_size:"2",pack_price}]})]).status,0);
}
assert.notEqual(spawnSync(bin,[flag,JSON.stringify({from:1,to:1,items:[{name:"x",amount:"1",pack_price:"2"}]})]).status,0);
const large={from:1,to:999,items:[{name:"x",amount:"999999.999",pack_size:"1/999",pack_price:"999999999.99"}]};
const cents=998000999002n*99999999999n;
const bigTotal=String(cents/100n)+"."+String(cents%100n).padStart(2,"0");
assert.equal(JSON.parse(run([flag,JSON.stringify(large)])).budget.total,bigTotal);
for(const [args,expected] of [[priceArgs,costs],[packArgs,packed],[{request:JSON.stringify(pantry)},stockResult],[{request:JSON.stringify(data)},result]])
for(const opts of [["--allow",name],["--allow",name,"--defer-tools"],["--desktop-agent"]]){
 const params={name,arguments:args};
 const msgs=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"},
 {id:2,method:"tools/call",params:opts.includes("--defer-tools")?{name:"agenticos.call",arguments:params}:params}];
 const reply=run(["--mcp",...opts],msgs.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n");
 assert.deepEqual(JSON.parse(reply.trim().split("\n").pop()).result.structuredContent,expected);
}
console.log("CLI、份量邊界、工具探索與三種 MCP 模式通過");
const pkg=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="utilities.recipe").package);
assert.equal(pkg.revision,4);
const upgrade=require("node:fs").readFileSync("apps/bundled-view-updates.tsv","utf8").split("\n").find(line=>line.startsWith(pkg.id+"\t"));
assert.equal(upgrade.split("\t")[2],require("node:crypto").createHash("sha256").update(JSON.stringify(pkg.view)).digest("hex"));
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
  const out=page.locator(".row output:not(.buy):not(.packs):not(.cost)");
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
  await page.click("#clear");await page.check("#stock");
  await page.fill("#from","2");await page.fill("#to","3");
  await page.click("summary");
  await page.fill("#paste","麵粉\t1 1/2\t杯\t2\n牛奶\t3/4\t杯\t1/2\n雞蛋\t2\t顆\t4\n鹽");
  await page.click("#append");
  assert.deepEqual(await page.locator(".buy").allTextContents(),["1/4","5/8","0","—"]);
  assert.match(await page.textContent("#capacity"),/1/);
  for(const width of [340,640,780,980]){
   await page.setViewportSize({width,height:620});
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),locale+width);
  }
  if(output&&locale==="zh-TW"&&engine===chromium)await page.screenshot({path:output+"/pantry.png",fullPage:true});
  await page.click("#shopping");
  assert.deepEqual((await page.evaluate(()=>window.copied)).split("\n").slice(1),["麵粉\t1/4\t杯","牛奶\t5/8\t杯"]);
  const stock=page.locator(".row label:nth-child(5) input");
  await stock.first().fill("0");assert.match(await page.textContent("#capacity"),/0/);
  await stock.first().fill("5");await stock.nth(1).fill("1 1/8");
  assert(await page.isDisabled("#shopping"));
  await stock.last().fill("1");assert(await page.isDisabled("#copy"));
  await page.uncheck("#stock");assert(await page.isEnabled("#copy"));
  await page.check("#stock");assert.equal(await stock.first().inputValue(),"5");
  await page.click("#clear");await page.click("summary");
  await page.fill("#paste","麵粉\t1 1/2\t杯\t2\t1/8\n牛奶\t3/4\t杯\t1/2\t1/2\n雞蛋\t2\t顆\t4\t6\n鹽");
  await page.click("#append");
  assert.deepEqual(await page.locator(".packs").allTextContents(),["2","2","0","—"]);
  await page.click("#shopping");
  assert.deepEqual((await page.evaluate(()=>window.copied)).split("\n").slice(1),["麵粉\t1/4\t杯\t1/8\t2","牛奶\t5/8\t杯\t1/2\t2"]);
  await page.click("#copy");
  assert.equal((await page.evaluate(()=>window.copied)).split("\n")[1],"麵粉\t1 1/2\t杯\t2 1/4\t2\t1/4\t1/8\t2");
  for(const width of [980,640,340]){
   await page.setViewportSize({width,height:620});
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
   if(output&&locale==="zh-TW"&&engine===chromium)await page.screenshot({path:output+"/pack-"+width+".png",fullPage:true});
  }
  await page.click("#clear");await page.click("summary");
  await page.fill("#paste","麵粉\t1 1/2\t杯\t2\t1/4\t12.30\n牛奶\t3/4\t杯\t1/2\t1/2\t0.99\n雞蛋\t2\t顆\t4\t6\t35\n鹽");
  await page.click("#append");
  assert.deepEqual(await page.locator(".cost").allTextContents(),["12.30","1.98","0.00","—"]);
  assert.match(await page.textContent("#budget"),/14\.28/);
  await page.click("#shopping");
  assert.deepEqual((await page.evaluate(()=>window.copied)).split("\n").slice(1),["麵粉\t1/4\t杯\t1/4\t1\t12.30\t12.30","牛奶\t5/8\t杯\t1/2\t2\t0.99\t1.98"]);
  const price=page.locator(".pricing input").nth(1);
  await price.fill("");
  assert.match(await page.textContent("#budget"),/12\.30/);
  assert.equal(await page.getAttribute("#budget","data-partial"),"true");
  await price.fill("0");
  assert.equal(await page.getAttribute("#budget","data-partial"),"false");
  await price.fill("1.012");
  assert(await page.isDisabled("#shopping"));
  assert.equal(await page.textContent("#budget"),"");
  await price.fill("0.99");
  for(const width of [340,640,980]){
   await page.setViewportSize({width,height:620});
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
   if(output&&locale==="zh-TW"&&engine===chromium)await page.screenshot({path:output+"/budget-"+width+".png",fullPage:true});
  }
  await page.click("#clear");await page.click("summary");await page.fill("#from","1");await page.fill("#to","999");
  await page.fill("#paste","X\t999999.999\tg\t0\t1/999\t999999999.99");await page.click("#append");
  assert.equal(await page.textContent(".cost"),bigTotal);
  await page.locator(".row label:nth-child(7) input").first().fill("0");
  assert(await page.isDisabled("#shopping"));
  await page.uncheck("#stock");assert(await page.isEnabled("#copy"));
  assert.deepEqual(errors,[]);await page.close();
 }
 console.log(engine.name(),"四語與窄視窗通過");
 }finally{await browser.close();}
}
})().catch(e=>{console.error(e);process.exitCode=1});
