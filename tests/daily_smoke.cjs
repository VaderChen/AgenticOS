const assert=require("node:assert/strict"),fs=require("node:fs");
const {chromium,webkit}=require("playwright");
const [folder]=process.argv.slice(2);
const pkg=JSON.parse(JSON.parse(fs.readFileSync(folder+"/catalog.json","utf8")).find(a=>a.id==="utilities.daily").package);
(async()=>{
 for(const engine of [chromium,webkit]){
 const browser=await engine.launch(engine===webkit&&process.env.WEBKIT_BIN?{executablePath:process.env.WEBKIT_BIN}:{});
 try{
 for(const locale of ["zh-TW","en","ja","ko"]){
 const page=await browser.newPage({locale,viewport:{width:900,height:710}});
 const errors=[];page.on("pageerror",e=>{errors.push(e.message);console.error(e)});page.setDefaultTimeout(3500);
 await page.route("**/*",r=>r.fulfill(r.request().url().endsWith("/app.js")?{body:pkg.view.script,contentType:"text/javascript; charset=utf-8"}:{body:pkg.view.html,contentType:"text/html; charset=utf-8"}));
 await page.goto("https://daily.test/");
 const active=page.locator("#pages > article:not([hidden])"),select=id=>page.selectOption("#tool",id);
 assert.equal(await page.locator("#tool option").count(),7);
 assert.equal(await page.locator("#pages > article").count(),1);
 assert(await active.locator("#total").isVisible());
 await select("utilities.unit-price");
 await active.locator("#example").click();
 await active.locator("#target").fill("2000");
 assert.equal(await active.locator("#basket b").innerText(),"181.00");
 const offer=active.locator(".row").first();
 await offer.locator("label:nth-child(5) input").fill("2");
 await offer.locator("label:nth-child(8) input").fill("100");
 assert.equal(await active.locator("#basket > .bar b").innerText(),"110.00");
 await select("office.percentage");
 await active.locator("#reverse").click();await active.locator("#example").click();
 assert.equal(await active.locator("#answer").innerText(),"1200.00");
 await select("utilities.trip-cost");await active.locator("#example").click();
 await active.locator("#km").fill("12.5 + 8＋129.5");
 assert((await active.locator("#legsHint").innerText()).includes("150.000"));
 await active.locator("#km").fill("150");

 assert.equal(await active.locator("article strong").count(),2);
 await active.locator("#transit").check();
 await active.locator("#fare").fill("95");
 await active.locator("#transfer").fill("10.01");
 assert.equal(await active.locator("#results strong").last().innerText(),"295.01");
 if(locale==="zh-TW"&&engine===chromium)await page.screenshot({path:folder+"/transport.png",fullPage:true});
 await select("utilities.energy-cost");await active.locator("#days").fill("17");
 assert.equal(await active.locator(".track").count(),2);
 if(locale==="zh-TW"&&engine===chromium)await page.screenshot({path:folder+"/daily.png"});
 await select("utilities.recipe");
 await active.locator("#clear").click();await active.locator("summary").first().click();
 await active.locator("#paste").fill("麵粉\t2\t杯");await active.locator("#append").click();
 assert.equal(await active.locator(".row").count(),1);
 await select("utilities.meal-plan");
 assert.equal(await active.locator("#total").innerText(),"108.00");
 await active.locator("#mp--1-to").fill("4");
 assert.equal(await active.locator("#total").innerText(),"156.00");
 await select("utilities.unit-price");assert.equal(await active.locator("#target").inputValue(),"2000");
 assert.equal(await active.locator("#basket > .bar b").innerText(),"110.00");
 await select("utilities.energy-cost");assert.equal(await active.locator("#days").inputValue(),"17");
 await select("office.percentage");assert.equal(await active.locator("#answer").innerText(),"1200.00");
 assert.equal(await page.locator("#pages > article").count(),7);
 await page.setViewportSize({width:360,height:590});
 for(const id of await page.locator("#tool option").evaluateAll(nodes=>nodes.map(n=>n.value))){
  await select(id);
  if(id==="utilities.meal-plan")assert.equal(await active.locator("#total").innerText(),"156.00");
  if(id==="utilities.trip-cost")assert.equal(await active.locator("#results strong").last().innerText(),"295.01");
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),id);
 }
 assert.deepEqual(errors,[]);await page.close();
 }
 console.log(engine.name(),"生活試算七頁、四語系、窄版與跨頁保留通過");
 }finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
