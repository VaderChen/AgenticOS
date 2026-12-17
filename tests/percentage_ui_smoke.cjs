const assert=require("node:assert/strict"),fs=require("node:fs");
const {chromium,webkit}=require("playwright");
const folder=process.argv[2];
(async()=>{
 for(const engine of [chromium,webkit]){
  const browser=await engine.launch(engine===webkit&&process.env.WEBKIT_BIN?{executablePath:process.env.WEBKIT_BIN}:{});
  try{
   for(const locale of ["zh-TW","en","ja","ko"]){
    const page=await browser.newPage({locale,viewport:{width:740,height:530}});
    const errors=[];page.on("pageerror",e=>errors.push(e.message));page.setDefaultTimeout(3000);
    await page.addInitScript(()=>Object.defineProperty(navigator,"clipboard",{value:{writeText:async text=>window.copied=text}}));
    await page.route("**/*",r=>{
     const script=r.request().url().endsWith("app.js");
     return r.fulfill({body:fs.readFileSync("apps/percentage/"+(script?"app.js":"index.html")),contentType:(script?"text/javascript":"text/html")+"; charset=utf-8"});
    });
    await page.goto("https://percentage.test/");
    for(const [mode,value] of [["share","35.00%"],["change","25.00%"],["adjust","960.00"],["reverse","1200.00"]]){
     await page.click("#"+mode);await page.click("#example");
     assert.equal(await page.innerText("#answer"),value);
    }
    if(folder&&locale==="zh-TW"&&engine===chromium)await page.screenshot({path:folder+"/desktop.png"});
    await page.click("#copy");
    assert.equal(await page.evaluate(()=>window.copied),"1200.00");
    await page.fill("#b","-100");assert(await page.isDisabled("#copy"));
    await page.click("#change");assert.equal(await page.inputValue("#a"),"80");
    await page.fill("#a","200");await page.fill("#b","199");await page.selectOption("#digits","0");
    assert.equal(await page.innerText("#answer"),"-1%");
    await page.setViewportSize({width:330,height:560});
    await page.click("#adjust");await page.fill("#a","999999999999.9999");await page.fill("#b","999999999999.9999");await page.selectOption("#digits","4");
    assert.equal(await page.innerText("#answer"),"10000000000999997999999.9999");
    assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
    await page.click("#clear");assert(await page.isDisabled("#copy"));
    assert.deepEqual(errors,[]);await page.close();
   }
   console.log(engine.name(),"四語系、四種模式、剪貼簿、輸入保留與窄版通過");
  }finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
