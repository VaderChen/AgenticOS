// 以桌面套件和正式單次請求檢查排程，模擬視窗訊息通道與剪貼簿。
'use strict';
const {chromium,webkit}=require('playwright');
const {execFileSync}=require('node:child_process');
const fs=require('node:fs');
const assert=require('node:assert/strict');
const [bin='target/debug/agenticos',dir]=process.argv.slice(2);
const run=(args,input)=>execFileSync(bin,args,{input,encoding:'utf8',maxBuffer:32<<20,timeout:30000});
const pkg=JSON.parse(run(['--bundled-apps-json'])).find(a=>a.id==='office.meeting-windows');
const {view}=JSON.parse(pkg.package);
const colors=[...fs.readFileSync(__dirname+'/../linux/theme.def','utf8').matchAll(/^AOS_COLOR\((.+)\)$/gm)]
 .map(match=>match[1].split(',').map(field=>field.trim()));
const presets=[...fs.readFileSync(__dirname+'/../linux/theme-presets.def','utf8').matchAll(/^AOS_THEME\((.+)\)$/gm)]
 .map(match=>match[1].split(',').map(field=>field.trim()));
(async()=>{
 for(const engine of [chromium,webkit]){
  const browser=await engine.launch(engine===webkit?{executablePath:process.env.WEBKIT_BIN}:{});
  try{
   const page=await browser.newPage({viewport:{width:1024,height:720},locale:'zh-TW',timezoneId:'America/New_York'});
   page.setDefaultTimeout(10000);
   let clip='',count=0,hold,release;
   const errors=[];
   page.on('pageerror',e=>errors.push(e.message));
   await page.exposeFunction('nativeCall',async message=>{
     if(message.startsWith('clip\n')){clip=message.slice(5);return 'OK'}
     assert(message.startsWith('analysis\n'));
     count++;
     if(hold)await hold;
     return run(['--local-tool','--analysis-request'],message.slice(9));
   });
   await page.addInitScript(()=>Object.defineProperty(window,'webkit',{value:{messageHandlers:{
     documentEditor:{postMessage:t=>window.nativeCall(t)}
   }}}));
   await page.route('**/*',r=>r.fulfill(r.request().url().endsWith('/app.js')?
     {body:view.script,contentType:'text/javascript'}:{body:view.html,contentType:'text/html;charset=utf-8'}));
   await page.goto('https://schedule.test/');
   await page.addStyleTag({path:__dirname+'/../linux/webview/controls.css'});
   const wait=()=>page.waitForSelector('#form[aria-busy=false]');
   const click=async id=>{await page.click('#'+id);await wait()};
   const copy=async id=>{
     clip='';
     await click(id);
     assert(clip);
     return clip;
   };
   const shot=async name=>{if(dir)await page.screenshot({path:dir+'/'+engine.name()+'-'+name+'.png',fullPage:true})};
   assert(await page.locator('#cities option').count()>20);
   await page.focus('#demo');await page.keyboard.press('Enter');await wait();
   assert.equal(count,1);
   assert.equal(await page.locator('.choice').count(),5,await page.innerText('#message'));
   assert.match(await page.innerText('#latest'),/10:15 UTC/);
   assert.match(await page.innerText('#rows'),/16:30/);
   for(const width of [1024,320,360,760,840,845,960]){
     await page.setViewportSize({width,height:720});
     assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),engine.name()+' '+width);
     if([1024,360].includes(width))await shot(width);
   }
   await page.setViewportSize({width:1024,height:720});
   for(const [i,preset] of presets.entries()){
     const vars=Object.fromEntries(colors.map(color=>[color[1],'#'+color[2+i]]));
     await page.evaluate(vars=>{for(const [name,value] of Object.entries(vars))
       document.documentElement.style.setProperty('--aos-'+name,value)},
       {...vars,'color-scheme':preset.at(-1)==='1'?'dark':'light',radius:preset[3]+'px'});
     if(preset[1]==='midnight')await shot('midnight');
   }
   const req=JSON.parse(await copy('copyRequest'));
   const result=JSON.parse(run(['--meeting-windows','-'],JSON.stringify(req)));
   assert.deepEqual((await copy('copySlots')).split('\n'),result.slots);
   const poll=JSON.parse(await copy('poll'));
   assert.deepEqual(poll.slots,result.slots);
   assert(poll.people.every(p=>p.votes==='-----'));
   assert.equal(JSON.parse(run(['--meeting-poll','-'],JSON.stringify(poll))).items[0].status,'waiting');
   await page.focus('#option0');await page.keyboard.press('ArrowDown');
   assert((await copy('copyLocal')).includes(result.slots[1]));
   await page.fill('#days','14');
   assert(await page.isHidden('#results')&&await page.isDisabled('#poll'));
   await click('run');await click('next');
   assert.equal(await page.innerText('#page'),'7–10 / 10');
   await click('prev');assert.equal(await page.innerText('#page'),'1–6 / 10');
   await click('add');
   const person=page.locator('.person').last();
   assert(await person.locator('input[name=name]').evaluate(el=>document.activeElement===el));
   await person.locator('.remove').click();
   assert.equal(await page.locator('.person').count(),3);
   for(let i=0;i<5;i++)await page.locator('.day').nth(i).click();
   const before=count;
   await click('run');
   assert.equal(count,before);
   assert.match(await page.innerText('#message'),/工作日/);
   await page.locator('.day').first().click();
   await page.fill('input[name=zone]','No/Where');await click('run');
   assert(await page.isHidden('#results'));
   assert(await page.isVisible('#message.error'));
   await page.fill('input[name=zone]','台北');
   await page.fill('#minutes','180');await click('run');
   assert.match(await page.innerText('#empty'),/找不到/);
   hold=new Promise(resolve=>release=resolve);
   await page.click('#demo');
   await page.waitForSelector('#form[aria-busy=true]');
   await page.fill('#minutes','10');
   release();await wait();
   assert(await page.isHidden('#results')&&await page.isDisabled('#poll'));
   assert.deepEqual(errors,[]);
   console.log(engine.name(),'班表編輯、鍵盤、翻頁、剪貼簿、無交集與過期回覆通過');
  }finally{await browser.close()}
 }
})().catch(error=>{console.error(error);process.exitCode=1});
