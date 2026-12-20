// 載入已打包的視窗，以真實分析工具處理資料。僅替代視窗傳輸層與剪貼簿。
'use strict';
const {chromium,webkit}=require('playwright');
const {execFileSync}=require('node:child_process');
const fs=require('node:fs');
const assert=require('node:assert/strict');
const [binary='target/debug/agenticos',dir]=process.argv.slice(2);
const run=(args,input)=>execFileSync(binary,args,{input,encoding:'utf8',maxBuffer:32<<20,timeout:30000});
const packages=JSON.parse(run(['--bundled-apps-json']));
const colors=[...fs.readFileSync(__dirname+'/../linux/theme.def','utf8').matchAll(/^AOS_COLOR\((.+)\)$/gm)]
 .map(match=>match[1].split(',').map(field=>field.trim()));
const presets=[...fs.readFileSync(__dirname+'/../linux/theme-presets.def','utf8').matchAll(/^AOS_THEME\((.+)\)$/gm)]
 .map(match=>match[1].split(',').map(field=>field.trim()));
(async()=>{
 for(const engine of [chromium,webkit]){
  const browser=await engine.launch(engine===webkit?{executablePath:process.env.WEBKIT_BIN}:{});
  try{
   const page=await browser.newPage({viewport:{width:1024,height:720},locale:'zh-TW'});
   page.setDefaultTimeout(8500);
   let clip='',hold,release;
   const errors=[];
   page.on('pageerror',e=>errors.push(e.message));
   await page.exposeFunction('nativeCall',async message=>{
     if(message.startsWith('clip\n')){clip=message.slice(5);return 'OK'}
     assert(message.startsWith('analysis\n'));
     if(hold)await hold;
     return run(['--local-tool','--analysis-request'],message.slice(9));
   });
   await page.addInitScript(()=>Object.defineProperty(window,'webkit',{value:{messageHandlers:{
     documentEditor:{postMessage:t=>window.nativeCall(t)}
   }}}));
   await page.route('**/*',r=>{
     const url=new URL(r.request().url());
     const view=JSON.parse(packages.find(a=>a.id===url.hostname).package).view;
     return r.fulfill(url.pathname==='/app.js'?{body:view.script,contentType:'text/javascript'}:
       {body:view.html,contentType:'text/html;charset=utf-8'});
   });
   async function open(id){
     await page.goto('https://'+id+'/');
     await page.addStyleTag({path:__dirname+'/../linux/webview/controls.css'});
   }
   await open('office.table-mask');
   const wait=()=>page.waitForSelector('main[aria-busy=false]');
   const click=async id=>{await page.click('#'+id);await wait()};
   const copy=async id=>{clip='';await click(id);assert(clip);return clip};
   const shot=async name=>{if(dir)await page.screenshot({path:dir+'/'+engine.name()+'-'+name+'.png',fullPage:true})};
   await click('read');
   assert(await page.locator('#source').evaluate(el=>document.activeElement===el && el.getAttribute('aria-invalid')==='true'));
   await page.focus('#demo');await page.keyboard.press('Enter');await wait();
   await page.waitForSelector('#result');
   assert(await page.isHidden('#source'));
   assert.equal(await page.locator('#col0').getAttribute('data-action'),'alias');
   assert.equal(await page.locator('#rows tr').count(),3);
   const policy=JSON.parse(await copy('policy'));
   assert(!('data' in policy));
   const text=await copy('copy');
   assert.equal(text,JSON.parse(run(['--table-mask','-'],JSON.stringify({...policy,data:await page.inputValue('#source')}))).text);
   for(const word of ['小安','小晴','自取','分機 101'])assert(!text.includes(word));
   assert(text.includes('ID1-001,•••,北區,280'));
   await click('view');assert.equal(await page.inputValue('#raw'),text);
   await click('view');
   for(const width of [1024,320,360,768,781,900]){
     await page.setViewportSize({width,height:720});
     assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),engine.name()+' '+width);
     if([1024,360].includes(width))await shot('mask'+width);
   }
   await page.setViewportSize({width:1024,height:720});
   for(const [i,preset] of presets.entries()){
     const vars=Object.fromEntries(colors.map(color=>[color[1],'#'+color[2+i]]));
     await page.evaluate(vars=>{for(const [name,value] of Object.entries(vars))
       document.documentElement.style.setProperty('--aos-'+name,value)},
       {...vars,'color-scheme':preset.at(-1)==='1'?'dark':'light',radius:preset[3]+'px'});
     if(preset[1]==='midnight')await shot('midnight');
   }
   if(process.env.AXE_PATH){
     await page.addScriptTag({path:process.env.AXE_PATH});
     const failures=await page.evaluate(async()=> (await window.axe.run(document)).violations.map(v=>[v.id,v.nodes.map(n=>n.target)]));
     console.log('無障礙檢查',engine.name(),JSON.stringify(failures));
   }
   await click('all');
   assert(await page.isHidden('#result')&&!await page.innerText('#rows'));
   await click('run');assert(!(await copy('copy')).includes('ID1'));
   await click('clear');
   await page.fill('#source','客戶,標籤\nA,<img src=x>\nB,乙');
   await page.keyboard.press('Control+Enter');await wait();
   assert.equal(await page.inputValue('#col0'),'mask');
   await page.selectOption('#col0','drop');await page.selectOption('#col1','drop');await click('run');
   assert(await page.isHidden('#result'));assert.match(await page.innerText('#message'),/至少/);
   await page.selectOption('#col1','keep');await page.keyboard.press('Meta+Enter');await wait();
   assert.equal(await page.locator('#rows img').count(),0);
   assert.equal(await copy('copy'),'標籤\n<img src=x>\n乙');
   await page.selectOption('#to','tsv');assert(await page.isHidden('#result'));
   await click('hide');await page.fill('#source','人,金額\nA,=1+2');
   assert(await page.isDisabled('#policy')&&await page.isDisabled('#run'));
   await click('read');await page.selectOption('#col1','keep');
   hold=new Promise(resolve=>release=resolve);
   await page.click('#run');
   await page.selectOption('#col1','drop');
   release();await wait();hold=null;
   assert(await page.isHidden('#result'));
   await click('run');assert.equal(await copy('copy'),'人\n•••');
   await click('clear');await page.fill('#source','欄名,欄名\n密,密');
   await click('read');
   assert.match(await page.innerText('#message'),/重複/);
   assert.equal(await page.locator('#rules select').count(),0);
   await open('development.flow-studio');
   await page.selectOption('#example','mask');await page.click('#load');
   await page.click('#check');await page.waitForSelector('#steps li');
   await page.click('#run');await page.waitForSelector('#copy:enabled');
   clip='';await page.click('#copy');await page.waitForFunction(()=>document.querySelector('#status').textContent.includes('複製'));
   assert(clip.includes('ID1-001')&&clip.includes('400')&&clip.includes('450')&&!clip.includes('小安')&&!clip.includes('分機'),clip);
   const rows=JSON.parse(clip)['各客戶合計'];
   assert.deepEqual(rows,[{客戶代號:'ID1-001',筆數:'2',金額:'400'},{客戶代號:'ID1-002',筆數:'1',金額:'450'}]);
   await page.waitForSelector('#batchTable tbody tr');
   assert.equal(await page.locator('#batchTable tbody tr').count(),2);
   await shot('mask-flow');
   await page.click('#viewBatch');assert.deepEqual(JSON.parse(await page.innerText('#json')),JSON.parse(clip));
   assert.deepEqual(errors,[]);
   console.log(engine.name(),'主題與窄視窗、鍵盤操作、剪貼簿、舊回覆、流程彙總通過');
  }finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
