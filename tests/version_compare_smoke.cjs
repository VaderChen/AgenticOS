const assert=require('node:assert/strict'),{execFileSync}=require('node:child_process'),{chromium,webkit}=require("playwright");
const bin=process.argv[2];
const run=(...args)=>JSON.parse(execFileSync(bin,args,{encoding:'utf8',maxBuffer:32*1024*1024}));
const pkg=JSON.parse(run('--bundled-apps-json').find(a=>a.id==='development.version-compare').package);
(async()=>{
 for(const engine of [chromium,webkit]){
  const b=await engine.launch(engine===webkit?{executablePath:process.env.WEBKIT_BIN}:{});
  try{for(const locale of ['zh-TW','en','ja','ko']){
   const page=await b.newPage({locale,viewport:{width:840,height:620}});
   page.setDefaultTimeout(3500);
   const errors=[];
   page.on('pageerror',e=>errors.push(e.message));
   await page.route('**/*',r=>r.fulfill(r.request().url().endsWith('/app.js')?{body:pkg.view.script,contentType:'text/javascript; charset=utf-8'}:{body:pkg.view.html,contentType:'text/html; charset=utf-8'}));
   await page.goto('https://versions.test/');
   await page.evaluate(()=>Object.defineProperty(navigator,'clipboard',{value:{writeText:text=>window.exported=text}}));
   await page.click('#demo');
   assert.equal(await page.textContent('#top'),'2.0.0-rc.10');
   assert.equal(await page.locator('#rows tr.newer').count(),3);
   const versions=(await page.inputValue('#versions')).split('\n');
   const result=run('--compare-versions',JSON.stringify({versions}));
   assert.deepEqual(await page.locator('#rows tr td:first-child').allTextContents(),result.items.map(i=>i.version));
   if(engine===chromium&&locale==='zh-TW')await page.screenshot({path:'build/semver-ui/versions.png'});
   await page.check('#stable');
   await page.click('#copyTop');
   assert.equal(await page.evaluate(()=>window.exported),'1.10.0');
   await page.click('#copy');
   assert.equal((await page.evaluate(()=>window.exported)).split('\n').length,4);
   await page.fill('#versions','1.0.0-01');
   assert(await page.isDisabled('#copy'));
   await page.fill('#versions','9007199254740992.0.0\n9007199254740993.0.0');
   assert.equal(await page.textContent('#top'),'9007199254740993.0.0');
   await page.setViewportSize({width:350,height:550});
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
   await page.click('#reset');
   assert.equal(await page.inputValue('#versions'),'');
   assert.deepEqual(errors,[]);
   await page.close();
   console.log(engine.name(),locale,'通過');
  }}finally{await b.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
