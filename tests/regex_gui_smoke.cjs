"use strict";
const assert=require("node:assert/strict"),fs=require("node:fs");
const {execFileSync}=require("node:child_process");
const {webkit,chromium}=require("playwright");
const binary=process.argv[2]||"target/debug/agenticos";
function call(args,input){
  return execFileSync(binary,args,{input,encoding:"utf8",timeout:10000,maxBuffer:16*1024*1024});
}
const catalog=JSON.parse(call(["--bundled-apps-json"]));
const app=JSON.parse(catalog.find(a=>a.id==="development.regex").package);
assert.equal(app.category,"development");
async function check(browser,locale,width){
  const page=await browser.newPage({locale,viewport:{width,height:640}});
  const errors=[];
  page.setDefaultTimeout(4000);
  page.on("pageerror",e=>errors.push(e.message));
  await page.route("**/*",route=>{
    const js=route.request().url().endsWith("app.js");
    return route.fulfill({body:js?app.view.script:app.view.html,contentType:js?"text/javascript":"text/html; charset=utf-8"});
  });
  await page.exposeFunction("hostRegex",raw=>call(["--regex-ui"],raw));
  await page.addInitScript(()=>{
    Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage(s){
      if(s.startsWith("regex\n"))return window.hostRegex(s.slice(6));
      if(s.startsWith("clip\n")){window.copied=s.slice(5);return "OK";}
      throw Error("未知操作");
    }}}}});
  });
  await page.goto("https://regex.test/");
  await page.addStyleTag({content:fs.readFileSync("linux/webview/controls.css","utf8")});
  await page.addScriptTag({content:fs.readFileSync("linux/webview/controls.js","utf8")});
  assert.equal(await page.title(),app.name[locale]);
  const ready=()=>page.waitForSelector("#results",{state:"visible"});
  await page.click("#run");await ready();
  assert.equal(await page.locator("mark").count(),4);
  assert.match(await page.textContent("#preview"),/files: 18/);
  await page.fill("#text","😀甲=23\n乙=5");
  assert(await page.isHidden("#results"));
  await page.fill("#pattern","(?P<key>\\p{Han})=(\\d+)");
  await page.fill("#replacement","${key}: $2");
  await page.press("#text","Control+Enter");await ready();
  assert.deepEqual(await page.locator("mark").allTextContents(),["甲=23","乙=5"]);
  assert.deepEqual(await page.locator("details:first-child code").allTextContents(),["甲=23","甲","23"]);
  await page.click("#copy");
  assert.equal(await page.evaluate(()=>window.copied),"😀甲: 23\n乙: 5");
  await page.check("#records");
  assert(await page.isHidden("#replacement"));
  await page.click("#run");await ready();
  await page.click("#copy");
  assert.deepEqual(JSON.parse(await page.evaluate(()=>window.copied)),[{key:"甲","$2":"23"},{key:"乙","$2":"5"}]);
  await page.uncheck("#records");
  assert.equal(await page.inputValue("#replacement"),"${key}: $2");
  await page.fill("#pattern","x");await page.fill("#text","X".repeat(43));
  await page.fill("#replacement","");await page.check("#i");
  await page.click("#run");await ready();
  assert.equal(await page.locator("mark").count(),40);
  assert(await page.isDisabled("#copy"));
  assert.equal(await page.locator("details code").count(),1);
  const second=page.locator("details").nth(1);
  await second.locator("summary").click();
  await second.locator("code").waitFor();
  assert.equal(await second.locator("code").textContent(),"X");
  await second.locator("summary").click();
  await second.locator("summary").click();
  assert.equal(await page.locator("details code").count(),2);
  await page.click("#next");await ready();
  assert.equal(await page.locator("mark").count(),3);
  assert(await page.isDisabled("#next"));
  await page.click("#prev");await ready();
  assert.equal(await page.locator("mark").count(),40);
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await page.check("#records");
  await page.click("#run");await ready();
  await page.click("#next");await ready();
  assert.equal(await page.locator("mark").count(),3);
  await page.click("#copy");
  assert.deepEqual(JSON.parse(await page.evaluate(()=>window.copied)),Array(43).fill({"$0":"X"}));
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await page.click("#sample");
  assert(!await page.isChecked("#records") && await page.isVisible("#replacement"));
  await page.fill("#pattern","(");await page.click("#run");await page.waitForSelector("#status.error");
  assert(await page.isHidden("#results"));
  assert.deepEqual(errors,[]);
  await page.close();
}
(async()=>{
  for(const type of [webkit,chromium]){
    const browser=await type.launch();
    try{for(const [locale,width] of [["zh-TW",840],["en",320],["ja",375],["ko",600]]){
      await check(browser,locale,width);console.log(type.name(),locale,width,"通過");
    }}finally{await browser.close();}
  }
})().catch(e=>{console.error(e);process.exitCode=1;});
