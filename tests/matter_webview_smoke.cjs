"use strict";
// 從內建套件載入真實頁面。模擬控制器延遲、拒絕及離線，不觸碰使用者的裝置。
const assert=require("node:assert/strict"),path=require("node:path"),fs=require("node:fs");
const pw=require("playwright-core"),exec=require("node:child_process").execFileSync;
const bin=process.argv[2]||"target/debug/agenticos";
const catalog=JSON.parse(exec(bin,["--bundled-apps-json"],{maxBuffer:64*1024*1024}));
const app=JSON.parse(catalog.find(a=>a.id==="utilities.matter").package);
for(const [field,file] of [["html","index.html"],["script","app.js"]])
 assert.ok(app.view[field]===fs.readFileSync(path.join(__dirname,"../apps/matter",file),"utf8"),"請重建內建套件");
async function check(browser,engine,locale,width){
 const page=await browser.newPage({locale,viewport:{width,height:650}});
 const errors=[],actions=[];
 page.on("pageerror",e=>errors.push(e.message));page.setDefaultTimeout(5000);
 const wait=()=>page.waitForSelector('main[aria-busy="false"]');
 const click=async selector=>{await page.click(selector);await wait()};
 const shot=async tag=>{
  if(process.env.MATTER_SHOTS)await page.screenshot({path:path.join(process.env.MATTER_SHOTS,[engine,locale,tag].join("-")+".png")});
 };
 const layout=async()=>assert.deepEqual(await page.evaluate(()=>["html","main","section","dialog[open]","article",".end"].filter(s=>
  Array.from(document.querySelectorAll(s)).some(e=>e.scrollWidth>e.clientWidth+1))),[]);
 const devices=[
  {id:"peer1",label:"客廳立燈",vendor:"Matter",product:"LED",online:true,endpoints:[{endpoint:1,on:false,light:true}]},
  {id:"peer2",label:"工作室插座",vendor:"Matter",product:"USB",online:true,endpoints:[{endpoint:1,on:true},{endpoint:2,on:null}]},
  {id:"peer3",label:"玄關燈",vendor:"Matter",product:"LED",online:false,endpoints:[{endpoint:1,on:true,light:true}]}
 ];
 const key='input[data-key="peer1/1"]';
 let running=false,busy=false,read=0,pending=null,fail=false;
 try{
  await page.route("**/*",route=>route.fulfill(route.request().url().endsWith("/app.js")?
   {body:app.view.script,contentType:"application/javascript;charset=utf-8"}:
   {body:app.view.html,contentType:"text/html;charset=utf-8",headers:{"Content-Security-Policy":"default-src 'none';style-src 'unsafe-inline';script-src 'self'"}}));
  await page.exposeFunction("exchange",msg=>{
   if(msg==="close"){actions.push(msg);return "OK"}
   assert.ok(msg.startsWith("matter\n"));
   const req=JSON.parse(msg.slice(7));
   if(req.action==="list"){
    read++;
    if(fail)return JSON.stringify({error:"unavailable"});
    if(pending&&read>=pending.after){devices[0].endpoints[0].on=pending.on;pending=null}
    return JSON.stringify({running,busy,devices:running?devices:[]});
   }
   actions.push(req.action);
   if(req.action==="power"){
    assert.deepEqual(req,{action:"power",id:"peer1",endpoint:1,on:true});
    pending={after:read+2,on:req.on};
    return JSON.stringify({accepted:true});
   }
   if(req.action==="discover")return JSON.stringify({candidates:[{vendorId:1234,productId:5678,discriminator:312}]});
   if(req.action==="pair"){
    assert.equal(req.code,"1234-567-8901");
    devices.push({id:"peer4",label:'<img src=x onerror="alert(1)">'+"字".repeat(50),online:true,endpoints:[]});
    return JSON.stringify({id:"peer4"});
   }
   assert.deepEqual(req,{action:"unpair",id:"peer4"});devices.pop();
   return JSON.stringify({removed:req.id});
  });
  await page.addInitScript(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage:window.exchange}}}}));
  await page.goto("https://matter.test/");await wait();
  assert.equal(await page.title(),app.name[locale==="zh-TW"?"zh-Hant":locale]||app.name[locale]);
  assert.ok(await page.isDisabled("#add"));await layout();
  running=true;busy=true;await click("#emptyAction");
  assert.ok(await page.isDisabled("#add")&&await page.isDisabled(key));
  busy=false;await click("#refresh");await layout();await shot("devices");
  assert.ok(await page.isDisabled('input[data-key="peer2/2"]'));
  await click("[data-filter=offline]");
  assert.equal(await page.locator("article").count(),1);
  assert.ok(await page.isDisabled(".remove")&&await page.isDisabled("input[switch]"));
  assert.ok(!await page.isChecked("input[switch]"));
  await click("[data-filter=online]");assert.equal(await page.locator("article").count(),2);
  await page.focus(key);await page.keyboard.press("Space");
  await page.waitForSelector(key+":checked:enabled");await wait();
  assert.deepEqual(actions,["power"]);assert.equal(await page.evaluate(()=>document.activeElement.dataset.key),"peer1/1");
  await click("#add");await click("#discover");
  assert.equal(await page.locator("#nearby li").count(),1);await layout();await shot("discover");
  await page.fill("#code","invalid");await click("#pairButton");
  assert.equal(await page.getAttribute("#code","aria-invalid"),"true");
  await page.keyboard.press("Escape");await page.waitForFunction(()=>!document.querySelector("#code").value);
  await click("#add");await page.fill("#code","1234-567-8901");await page.keyboard.press("Enter");
  const remove='[data-key="remove/peer4"]';
  await page.waitForSelector(remove);
  assert.equal(await page.inputValue("#code"),"");assert.equal(await page.locator("#devices img").count(),0);
  assert.ok(await page.textContent("#devices").then(s=>s.includes("<img")));await layout();
  await click(remove);await page.waitForSelector("#keep:focus");await layout();
  await click("#keep");assert.deepEqual(actions,["power","discover","pair"]);
  await click(remove);await click("#removeButton");await page.waitForSelector(remove,{state:"detached"});
  fail=true;await page.evaluate(()=>document.dispatchEvent(new Event("visibilitychange")));
  await page.waitForSelector(key,{state:"detached"});
  assert.ok(await page.isDisabled("#add"));
  fail=false;await click("#emptyAction");await page.waitForSelector(key);
  await page.evaluate(()=>window.dispatchEvent(new Event("agenticos-editor-close")));
  await page.waitForTimeout(50);
  assert.deepEqual(actions,["power","discover","pair","unpair","close"]);assert.deepEqual(errors,[]);
  console.log(engine,locale,width,"控制器斷線與忙碌、篩選、鍵盤開燈、延遲確認、探索、配對、文字安全及移除確認通過");
 }finally{await page.close()}
}
(async()=>{
 for(const [engine,cases] of [["webkit",[["zh-TW",1000],["ja",375]]],["chromium",[["en",720],["ko",390]]]]){
  const browser=await pw[engine].launch(engine==="webkit"?{executablePath:process.env.GAMES_WEBKIT_BIN}:{});
  try{for(const [locale,width] of cases)await check(browser,engine,locale,width)}
  finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
