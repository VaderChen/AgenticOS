const assert=require('node:assert/strict'),{execFileSync}=require('node:child_process'),{chromium,webkit}=require("playwright");
const bin=process.argv[2],dir=process.argv[3]||'build/semver-ui';
require('node:fs').mkdirSync(dir,{recursive:true});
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
   if(engine===chromium&&locale==='zh-TW')await page.screenshot({path:dir+'/versions.png'});
   await page.check('#stable');
   await page.click('#copyTop');
   assert.equal(await page.evaluate(()=>window.exported),'1.10.0');
   await page.click('#copy');
   assert.equal((await page.evaluate(()=>window.exported)).split('\n').length,4);
   await page.uncheck('#stable');
   const candidates=['0.0.0','0.0.2-alpha','0.0.2','0.0.3','0.2.1','0.2.8','0.3.0','1.8.0','1.9.0+linux','1.9.0+arm','1.9.1','1.11.0','1.12.0','2.0.0-rc.2','2.0.0-rc.10','2.0.0','18446744073709551615.0.0'];
   await page.fill('#versions',candidates.join('\n'));
   for(const requirement of ['*','1.x','0.2.*','^0.0.2','~0.2.1','^0','0.2','1.9','<= 1.9','>1.9','=1.9.0+win','>=2.0.0-rc.2, <2.0.0','^18446744073709551615','>=1.9, <2']){
    const expected=run('--compare-versions',JSON.stringify({versions:candidates,requirement,current:'1.9.0'}));
    await page.fill('#requirement',requirement);
    assert.equal(await page.getAttribute('#requirement','aria-invalid'),null,requirement);
    assert.deepEqual(await page.locator('#rows tr td:first-child').allTextContents(),expected.items.map(i=>i.version),requirement);
    assert.equal(await page.locator('#match').evaluate(el=>!el.hasAttribute('data-miss')),expected.current_matches,requirement);
   }
   await page.check('#newer');
   assert.deepEqual(await page.locator('#rows td:first-child').allTextContents(),['1.12.0','1.11.0','1.9.1']);
   await page.click('#copyTop');
   assert.equal(await page.evaluate(()=>window.exported),'1.12.0');
   await page.setViewportSize({width:350,height:550});
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
   await page.setViewportSize({width:840,height:620});
   await page.fill('#versions','1.9.0+linux\nv1.9.1\n1.11.0\n1.12.0\n2.0.0-rc.2\n2.0.0');
   await page.check('#stable');
   if(locale==='zh-TW')await page.screenshot({path:dir+'/'+engine.name()+'-range.png',fullPage:true});
   await page.fill('#current','');
   assert(await page.isDisabled('#copy'));
   assert.equal(await page.getAttribute('#current','aria-invalid'),'true');
   await page.uncheck('#newer');
   for(const invalid of ['^01','1.*.3','1 || 2','>=1.0 <2','1.2.x-rc','1,'.repeat(32)+'1','1'.repeat(257)]){
    await page.fill('#requirement',invalid);
    assert.equal(await page.getAttribute('#requirement','aria-invalid'),'true',invalid);
    assert(await page.isDisabled('#copyTop'));
   }
   await page.fill('#requirement','^0.2');
   assert.equal(await page.locator('#rows tr').count(),0);
   assert(await page.isDisabled('#copy'));
   await page.click('#reset');
   assert.equal(await page.inputValue('#requirement'),'');
   assert(!await page.isChecked('#newer'));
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
