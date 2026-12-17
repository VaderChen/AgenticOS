const assert=require("node:assert/strict"),{execFileSync,spawnSync}=require("node:child_process");
const {chromium,webkit}=require("playwright");
const bin=process.argv[2];
function run(args,input){return execFileSync(bin,args,{input,encoding:"utf8",maxBuffer:32*1024*1024})}
const pkg=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="utilities.unit-price").package);
assert.equal(pkg.revision,4);
const hash=require("node:crypto").createHash("sha256").update(JSON.stringify(pkg.view)).digest("hex");
const upgrades=require("node:fs").readFileSync("apps/bundled-view-updates.tsv","utf8").split("\n").filter(x=>x.startsWith("utilities.unit-price\t"));
assert(upgrades.length>=4&&upgrades.every(x=>x.split("\t")[2]===hash));
const req={items:[{name:"A",price:"55",quantity:"500",unit:"g"},{name:"B",price:"140",quantity:"1.5",unit:"kg",discount:"10"}],target:"900"};
const args={request:JSON.stringify(req)},name="compare_unit_prices";
const result=JSON.parse(run(["--unit-price","-"],args.request));
assert.deepEqual(result.items.map(a=>[a.name,a.price,a.quantity,a.unit_price,a.best_unit,a.order]),[
 ["B","126.00","1500","8.4000",true,{cost:"126.00",bundles:1,extra:"600",best:false}],
 ["A","55.00","500","11.0000",false,{cost:"110.00",bundles:2,extra:"100",best:true}]]);
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify(args)])),result);
const query=JSON.parse(run(["--find-tools","app:單價比較","--json"]));
assert(query.matches.some(x=>x.tool.name===name));
const mixedReq=JSON.stringify({...req,target:"2000"});
const mixed=JSON.parse(run(["--unit-price",mixedReq]));
assert.deepEqual(mixed.basket,{status:"optimal",cost:"181.00",quantity:"2000",extra:"0",savings:"39.00",bundles:2,
 items:[{name:"B",index:2,bundles:1,subtotal:"126.00"},{name:"A",index:1,bundles:1,subtotal:"55.00"}]});
assert.equal(JSON.parse(run(["--unit-price",JSON.stringify({...req,target:"10000001"})])).basket.status,"limit");
assert.equal(result.exact_basket.status,"impossible");
assert.equal(mixed.exact_basket.premium,"0.00");
const exactReq=JSON.stringify({items:[{name:"A",price:"3",quantity:"3",unit:"pcs"},{name:"B",price:"2",quantity:"4",unit:"pcs"}],target:"6"});
const exactResult=JSON.parse(run(["--unit-price",exactReq]));
assert.deepEqual(exactResult.exact_basket,{status:"optimal",cost:"6.00",premium:"2.00",quantity:"6",extra:"0",bundles:2,
 items:[{name:"A",index:1,bundles:2,subtotal:"6.00"}]});
assert.equal(JSON.parse(run(["--unit-price",exactReq.replace('"6"','"20001"')])).exact_basket.status,"limit");
assert.equal(JSON.parse(run(["--unit-price",exactReq.replace('"6"','"5"')])).exact_basket.status,"impossible");
assert.equal(JSON.parse(run(["--unit-price",mixedReq.replace('"2000"','"0.001"')])).exact_basket.status,"impossible");
// 逐一列舉三種包裝可買的組合，獨立核對最低成本、剩餘量與組數。
for(let k=0;k<60;k++){
 const goal=k%15+1;
 const sizes=[k%7+1,k%5+2,k%9+1],prices=[k%3,k%5,k%8];
 const items=sizes.map((size,i)=>({name:"P",price:String(prices[i]),quantity:String(size),unit:"pcs"}));
 const {basket:plan,exact_basket:exact}=JSON.parse(run(["--unit-price",JSON.stringify({items,target:String(goal)})]));
 const options=[];
 for(let a=0;a<=Math.ceil(goal/sizes[0]);a++)
 for(let b=0;b<=Math.ceil(goal/sizes[1]);b++)
 for(let c=0;c<=Math.ceil(goal/sizes[2]);c++){
   const qty=a*sizes[0]+b*sizes[1]+c*sizes[2];
   if(qty>=goal)options.push([a*prices[0]+b*prices[1]+c*prices[2],qty,a+b+c]);
 }
 options.sort((a,b)=>a[0]-b[0]||a[1]-b[1]||a[2]-b[2]);
 const fit=options.find(x=>x[1]===goal);
 if(!fit)assert.equal(exact.status,"impossible");
 else {
   assert.deepEqual([Number(exact.cost),Number(exact.quantity),exact.bundles],fit);
   assert.equal(Number(exact.premium),fit[0]-options[0][0]);
   assert.equal(exact.items.reduce((sum,x)=>sum+x.bundles*sizes[x.index-1],0),goal);
 }
 assert.deepEqual([Number(plan.cost),Number(plan.quantity),plan.bundles],options[0]);
 assert.equal(plan.items.reduce((sum,x)=>sum+x.bundles*sizes[x.index-1],0),options[0][1]);
}
const rebateReq=JSON.stringify({target:"6",items:[
 {name:"A",price:"10.01",quantity:"3",unit:"pcs",discount:"50",rebate:"3.51"},
 {name:"B",price:"2",quantity:"4",unit:"pcs"}]});
const rebate=JSON.parse(run(["--unit-price",rebateReq]));
assert.equal(rebate.items[0].price,"1.50");
assert.equal(rebate.items[0].order.cost,"3.00");
assert.equal(rebate.basket.cost,"3.00");
assert.equal(rebate.exact_basket.premium,"0.00");
assert.equal(JSON.parse(run(["--unit-price"],"A\t10.01\t3\tpcs\t\t50\t5.01\nB\t2\t4\tpcs")).items[0].price,"0.00");
for(const invalid of ["5.02","-1","1.111"])assert.notEqual(spawnSync(bin,["--unit-price",rebateReq.replace("3.51",invalid)]).status,0);
const capReq=JSON.stringify({...req,budget:"181.25"});
const capped=JSON.parse(run(["--unit-price",capReq]));
assert.deepEqual(capped.basket,result.basket);
assert.equal(capped.target_shortfall,"0.00");
assert.equal(JSON.parse(run(["--unit-price",JSON.stringify({...req,budget:"109.25"})])).target_shortfall,"0.75");
assert.equal(capped.budget_basket.quantity,"2000");
assert.equal(capped.budget_basket.remaining,"0.25");
const budgetTest=(budget,items=req.items)=>JSON.parse(run(["--unit-price",JSON.stringify({items,budget})])).budget_basket;
assert.equal(budgetTest("0").status,"insufficient");
assert.equal(budgetTest("999999").status,"limit");
assert.equal(budgetTest("0",[{...req.items[0],rebate:"55"},req.items[1]]).status,"unbounded");
for(const budget of ["-1","1.001","xx"])assert.notEqual(spawnSync(bin,["--unit-price",JSON.stringify({...req,budget})]).status,0);
// 枚舉所有可負擔的搭配，核對數量、實付與組數。
for(let k=1;k<=36;k++){
 const cap=6+k%16,prices=[1+k%4,2+k%5,3+k%6],sizes=[2+k%3,3+k%4,5+k%7];
 const items=sizes.map((n,i)=>({name:"P"+i,unit:"pcs",quantity:String(n),price:String(prices[i])}));
 const plans=[];
 for(let a=0;a*prices[0]<=cap;a++)
 for(let b=0;b*prices[1]<=cap;b++)
 for(let c=0;c*prices[2]<=cap;c++){
   const cost=a*prices[0]+b*prices[1]+c*prices[2];
   if(cost<=cap)plans.push([a*sizes[0]+b*sizes[1]+c*sizes[2],cost,a+b+c]);
 }
 plans.sort((a,b)=>b[0]-a[0]||a[1]-b[1]||a[2]-b[2]);
 const plan=budgetTest(String(cap),items);
 assert.deepEqual([+plan.quantity,+plan.cost,plan.bundles],plans[0]);
 assert.equal(plan.items.reduce((n,x)=>n+sizes[x.index-1]*x.bundles,0),+plan.quantity);
}
for(const [request,expectedPlan] of [[capReq,capped],[rebateReq,rebate],[args.request,result],[mixedReq,mixed],[exactReq,exactResult]])
for(const deferred of [false,true]){
 const params={name,arguments:{request}};
 const msgs=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"},{method:"tools/call",id:2,params:deferred?{name:"agenticos.call",arguments:params}:params}];
 const reply=run(["--mcp","--allow",name,...(deferred?["--defer-tools"]:[])],msgs.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n");
 assert.deepEqual(JSON.parse(reply.trim().split("\n").pop()).result.structuredContent,expectedPlan);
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
  await page.fill("#target","2000");
  assert.equal(await page.locator("#basket b").textContent(),"181.00");
  assert.match(await page.locator("#basket small").textContent(),/39\.00/);
  await page.fill("#budget","181.25");
  assert.match(await page.innerText("#affordable"),/2000 g/);
  assert.equal(await page.innerText("#affordable b"),"181.00");
  assert.match(await page.innerText("#affordable small"),/0\.25/);
  await page.fill("#budget","180.25");
  assert.match(await page.innerText("#affordable>strong"),/0\.75/);
  if(locale==="zh-TW"&&process.env.SHOT&&engine===chromium)await page.screenshot({path:process.env.SHOT,fullPage:true});
  await page.setViewportSize({width:340,height:650});
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await page.fill("#budget","-1");assert(!await page.isVisible("#results"));
  await page.fill("#budget","0");assert(await page.isVisible("#affordable"));
  await page.fill("#budget","");assert(!await page.isVisible("#affordable"));
  await page.fill("#target","10000001");
  assert.equal(await page.locator("#basket b").count(),0);
  assert(await page.isVisible("#basket"));
  await page.fill("#target","900");
  await page.click("summary");await page.fill("#paste","A\t20\t1\tg\nB\t80\t2\tL");await page.click("#apply");
  assert(await page.isVisible("#importError"));assert.equal(await page.inputValue("#target"),"900");
  await page.fill("#paste","=X\t20\t500\tml\t2\nB\t45\t2\tL\t1\t10");await page.click("#apply");
  assert.deepEqual(await page.locator("tbody tr").first().locator("td").allTextContents(),["20.00","1000","2.0000"]);
  await page.evaluate(()=>Object.defineProperty(window,"webkit",{configurable:true,value:{messageHandlers:{documentEditor:{postMessage(text){window.report=text;return "OK"}}}}}));
  await page.click("#copy");assert((await page.evaluate(()=>window.report)).includes("\n'=X\t20.00"));
  assert(!await page.isVisible("#basket"));
  await page.fill("#target","3000");
  await page.click("#copy");
  assert.match(await page.evaluate(()=>window.report),/#1 =X\t3\t60\.00/);
  await page.click("summary");
  await page.fill("#paste","A\t3\t3\tpcs\nB\t2\t4\tpcs");await page.click("#apply");
  await page.fill("#target","6");
  assert.equal(await page.locator("#basket > .bar b").textContent(),"4.00");
  assert.equal(await page.locator(".exact b").textContent(),"6.00");
  assert.match(await page.locator(".exact small").textContent(),/2\.00/);
  await page.click("#copy");
  assert.match(await page.evaluate(()=>window.report),/#1 A\t2\t6\.00/);
  await page.fill("#target","5");assert.equal(await page.locator(".exact b").count(),0);
  assert(await page.isVisible(".exact"));
  await page.click("#add");assert(!await page.isVisible("#results"));await page.locator(".remove").last().click();assert(await page.isVisible("#results"));
  await page.click("summary");
  await page.fill("#paste","A\t10.01\t3\tpcs\t\t50\t3.51\nB\t2\t4\tpcs");await page.click("#apply");
  await page.fill("#target","6");
  assert.equal(await page.locator("#basket > .bar b").textContent(),rebate.basket.cost);
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await page.click("#copy");
  assert.match(await page.evaluate(()=>window.report),/#1 A\t2\t3\.00/);
  await page.fill("#budget","3.51");
  await page.click("#copy");assert.match(await page.evaluate(()=>window.report),/0\.01/);
  assert.match(await page.innerText("#affordable"),/7 /);
  const off=page.locator(".row").first().locator("label:nth-child(7) input");
  await off.fill("5.02");
  assert(!await page.isVisible("#results"));assert.equal(await off.getAttribute("aria-invalid"),"true");
  await off.fill("");
  assert.equal(await page.locator("#basket > .bar b").textContent(),"4.00");
  await page.click("summary");
  await page.fill("#paste","A\t10.01\t1\tpcs\t2\t10\t0.52\t50\nB\t11\t1\tpcs\t3\t0\t0\t100");
  await page.click("#apply");await page.fill("#target","5");
  assert.equal(await page.locator("#basket > .bar b").textContent(),"35.00");
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  const promo=page.locator(".row").first().locator("label:nth-child(8) input");
  if(locale==="zh-TW"){
    assert.equal(await page.locator(".row").first().locator("label:nth-child(2) span").textContent(),"單件原價");
    if(engine===chromium&&process.env.PROMO_SHOT){
      await page.setViewportSize({width:960,height:700});
      await page.screenshot({path:process.env.PROMO_SHOT,fullPage:true});
    }
  }
  await promo.fill("101");assert(!await page.isVisible("#results"));
  await promo.fill("");assert.equal(await page.locator(".promotion").count(),1);
  assert(await page.isVisible("#results"));
  await page.click("#reset");assert(!await page.isVisible("#results"));assert.deepEqual(errors,[]);
  await page.close();
 }}finally{await b.close()}
 console.log(engine.name(),"四語系、桌面、窄視窗、匯入及剪貼簿通過");
}})().catch(e=>{console.error(e);process.exitCode=1});
