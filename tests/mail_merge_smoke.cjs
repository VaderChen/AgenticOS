'use strict';
const assert=require('node:assert/strict');
const {execFileSync}=require('node:child_process');
const {chromium,webkit}=require('playwright');
const bin=process.argv[2]||'target/debug/agenticos';
const run=(args,input='')=>JSON.parse(execFileSync(bin,args,{encoding:'utf8',input,maxBuffer:32*1024*1024}));
const id='office.mail-merge';
const pkg=JSON.parse(run(['--bundled-apps-json']).find(a=>a.id===id).package);
const serve=r=>r.fulfill(r.request().url().endsWith('/app.js')?
 {body:pkg.view.script,contentType:'text/javascript; charset=utf-8'}:
 {body:pkg.view.html,contentType:'text/html; charset=utf-8'});
for(const q of ['批次套版','mail merge','app:'+id]){
 assert.equal(run(['--find-tools',q,'--limit','1','--json']).matches[0].tool.name,'mail_merge');
}
(async()=>{
 for(const engine of [chromium,webkit]){
  const browser=await engine.launch(engine===webkit?{executablePath:process.env.WEBKIT_BIN}:{});
  try{
   const errors=[];
   const open=async(locale,width)=>{
    const page=await browser.newPage({locale,viewport:{width,height:650}});
    page.setDefaultTimeout(4500);
    page.on('pageerror',e=>errors.push(e.message));
    await page.route('**/*',serve);
    await page.goto('https://merge.test/');
    await page.evaluate(()=>Object.defineProperty(navigator,'clipboard',{value:{writeText:s=>window.clip=s}}));
    assert.equal(await page.locator('[aria-invalid=true]').count(),0);
    await page.click('#example');
    return page;
   };
   const p=await open('zh-TW',940);
   const value=sel=>p.locator('#'+sel).textContent();
   const at=sel=>p.locator('#'+sel);
   const ready=()=>p.waitForFunction(()=>!document.getElementById('copy').disabled);
   const result=run(['--mail-merge','-'],JSON.stringify({template:await at('template').inputValue(),data:await at('data').inputValue()}));
   assert.equal(await value('draft'),result.items[0].text);
   assert.equal(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth&&document.querySelector('#draft').scrollHeight<=document.querySelector('#draft').clientHeight),true);
   if(process.argv[3])await p.screenshot({path:process.argv[3]+'/'+engine.name()+'-merge.png'});
   await at('next').click();
   assert.equal(await value('draft'),result.items[1].text);
   await at('copy').click();
   assert.equal(await p.evaluate(()=>window.clip),result.items[1].text);
   await at('jump').fill('4');
   await at('jump').press('Enter');
   assert.equal(await value('draft'),result.items[3].text);
   await at('all').click();
   assert.equal(await p.evaluate(()=>window.clip),result.items.map(i=>i.text).join('\n\n'));
   await at('template').fill('aXb');
   await at('template').evaluate(n=>n.setSelectionRange(1,2));
   await p.locator('#fields button').first().click();
   assert.equal(await at('template').inputValue(),'a{{姓名}}b');
   await at('clear').click();
   await p.check('[value=tsv]');
   await at('data').fill('姓名\t編號\n"<b>甲,乙</b>\n{{編號}}"\t001\n乙\t');
   await at('template').fill('{{姓名}} {{編號}}');
   await at('template').blur();
   assert.equal(await at('data').getAttribute('aria-invalid'),'true');
   assert.match(await value('status'),/3.*編號/);
   assert.equal(await at('all').isDisabled(),true);
   await at('allow').check();
   assert.equal(await value('draft'),'<b>甲,乙</b>\n{{編號}} 001');
   assert.equal(await p.locator('#draft b').count(),0);
   await at('data').fill('姓名\t編號\n甲\t1');
   await ready();
   await at('template').fill('{{不存在}}');
   assert.equal(await at('copy').isDisabled(),true);
   await at('template').blur();
   assert.equal(await at('template').getAttribute('aria-invalid'),'true');
   await at('data').evaluate(n=>{n.value='姓名'+String.fromCharCode(10)+('名'+String.fromCharCode(10)).repeat(4096);n.dispatchEvent(new Event('input'))});
   await at('template').fill('{{姓名}}');
   await ready();
   assert.equal(await at('all').isDisabled(),true);
   assert.equal(await p.locator('#records button').count(),4);
   await at('jump').fill('4096');
   await at('jump').press('Enter');
   assert.equal(await at('next').isDisabled(),true);
   await at('data').fill('姓名\n'+'a'.repeat(16385));
   await at('data').blur();
   assert.match(await value('status'),/16 KiB/);
   assert.equal(await at('copy').isDisabled(),true);
   await p.close();
   for(const locale of ['en','ja','ko','zh-TW']){
    const small=await open(locale,350);
    assert.ok(await small.evaluate(()=>document.documentElement.scrollWidth<=innerWidth&&!document.querySelector('#all').disabled),locale);
    await small.close();
   }
   assert.deepEqual(errors,[]);
   console.log(engine.name(),'四語、窄版、CLI 比對、選取插入、空白欄、純文字與 4096 筆分頁通過');
  }finally{await browser.close()}
 }
})().catch(error=>{console.error(error);process.exitCode=1});
