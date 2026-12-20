// 使用封裝後的網頁與實際分析指令，僅模擬視窗和剪貼簿傳輸。
"use strict";
const pw=require("playwright-core"),cp=require('node:child_process'),assert=require('node:assert/strict');
const [bin="target/debug/agenticos",dir]=process.argv.slice(2);
const apps=JSON.parse(cp.execFileSync(bin,["--bundled-apps-json"],{encoding:"utf8",maxBuffer:32<<20}));
const {view}=JSON.parse(apps.find(a=>a.id==="development.schema-migration").package);
(async()=>{
for (const engine of ['webkit','chromium']) {
 const browser=await pw[engine].launch(engine==='webkit'?{executablePath:process.env.WEBKIT_BIN}:{});
 try{
 for (const locale of ['zh-TW','en-US','ja-JP','ko-KR']){
 const page=await browser.newPage({locale, viewport:{width:956,height:632}});
 const errors=[]; let copied='', delay=0;
 page.on('pageerror',e=>errors.push(e.message));
 await page.exposeFunction('sendMsg',async msg=>{
  if(msg.startsWith('clip\n')){copied=msg.slice(5);return "OK"}
  assert(msg.startsWith("analysis\n"));
  const wait=delay;
  const out=cp.execFileSync(bin,['--local-tool','--analysis-request','--allow','schema_migration'],{input:msg.slice(9),encoding:'utf8'});
  if(wait)await new Promise(r=>setTimeout(r,wait));
  return out;
 });

 await page.addInitScript(()=>Object.defineProperty(window,"webkit",{value:{
    messageHandlers:{documentEditor:{postMessage:window.sendMsg}}
  }}));
 await page.route("**/*",route=>route.fulfill(route.request().url().endsWith("app.js")?
    {body:view.script,contentType:"text/javascript"}:{body:view.html,contentType:"text/html;charset=utf-8"}));
  await page.goto("https://development.schema-migration/");
  await page.addStyleTag({path:__dirname+"/../linux/webview/controls.css"});
 const ready=async n=>page.waitForFunction(count=>document.querySelectorAll('tbody tr').length===count&&!document.getElementById("copy").disabled,n,{timeout:5000});
 await ready(6);
 for(const width of [956,760,390,320]){
  await page.setViewportSize({width,height:width>=760?632:780});
  await page.waitForTimeout(50);
  const overflow=await page.evaluate(()=>document.documentElement.scrollWidth-innerWidth);
  assert(overflow<1,locale+width+' '+overflow);
  if(width===956 && locale==='zh-TW'){
   assert(await page.evaluate(()=>['before','after','samples'].every(id=>{
    const area=document.getElementById(id);
    return area.scrollHeight<=area.clientHeight+1;
   })), '範例應完整顯示');
   assert(await page.evaluate(()=>{const box=document.querySelector('.tablebox');return box.scrollHeight<=box.clientHeight+1}),'六個範例應完整顯示');
  }
  if(dir&&locale==='zh-TW'&&[956,390].includes(width))await page.screenshot({path:dir+'/'+engine+width+'.png',fullPage:true});
 }
 if(locale==='zh-TW'){
  await page.locator('button[data-state=regressed]').click();await ready(1);
  await page.locator('tbody button').click();
  assert.equal(await page.evaluate(()=>{let t=document.querySelector('#samples');return t.value.slice(t.selectionStart,t.selectionEnd)}),'{"qty":0}');
  await page.locator('#swap').click();await ready(6);
  assert.equal(await page.locator('tbody tr:nth-child(2) td').first().getAttribute('data-state'),'accepted');
  await page.fill('#samples',Array(17).fill('{"qty":2}').join('\n'));
  await page.keyboard.press('Control+Enter');await ready(8);
  await page.click('#next');await page.waitForFunction(()=>document.querySelector('tbody button')?.textContent==='9');
  await page.click('#next');await ready(1);
  await page.click('#prev');await ready(8);
  await page.click('#copy');await page.waitForTimeout(100);
  assert.equal(JSON.parse(copied).offset,8);
  await page.fill('#samples','{"qty":1,"qty":2}');await page.click('#run');await page.waitForSelector('#status.error');
  assert.equal(await page.locator('tbody tr').count(),0);
  await page.fill('#samples','{"qty":2}');delay=400;await page.click('#run');await page.fill('#samples','{}');
  await page.waitForTimeout(480);
  assert.equal(await page.locator('tbody tr').count(),0);
  delay=0;await page.click('#run');await ready(1);
 }
 assert.deepEqual(errors,[]);await page.close();console.log(engine,locale,'通過');
 }
 }finally{await browser.close()}
}
})().catch(e=>{console.error(e);process.exitCode=1});
