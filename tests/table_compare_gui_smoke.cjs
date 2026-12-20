'use strict';
const {chromium,webkit}=require('playwright-core');
const assert=require('node:assert/strict'), {execFileSync:exec}=require('node:child_process');
const bin=process.argv[2];
const catalog=JSON.parse(exec(bin,['--bundled-apps-json'],{maxBuffer:32<<20}));
const view=JSON.parse(catalog.find(a=>a.id==='office.table-compare').package).view;
const hash=require('node:crypto').createHash('sha256').update(JSON.stringify(view)).digest('hex');
assert(require('node:fs').readFileSync('apps/bundled-view-updates.tsv','utf8').split('\n')
 .some(line=>line.startsWith('office.table-compare\t')&&line.endsWith('\t'+hash)));
(async()=>{
 for(const engine of [chromium,webkit]){
  const browser=await engine.launch(engine===webkit?{executablePath:process.env.GAMES_WEBKIT_BIN}:{});
  try{
   for(const [locale,title] of [['zh-TW','表格比對'],['en','Table Compare'],['ja','表の比較'],['ko','표 비교']]){
   const page=await browser.newPage({locale,viewport:{width:980,height:720}});
   page.setDefaultTimeout(8000);
   const errors=[];page.on('pageerror',e=>errors.push(e.message));
   await page.route('**/*',r=>r.fulfill(r.request().url().endsWith('/app.js')?
    {body:view.script,contentType:'text/javascript; charset=utf-8'}:{body:view.html,contentType:'text/html; charset=utf-8'}));
   await page.goto('https://tables.test/');
   assert.equal(await page.title(),title);
   assert.equal(await page.textContent('#count'),'1–4 / 4');
   if(process.argv[3]&&locale==="zh-TW")await page.screenshot({path:process.argv[3]+'/'+engine.name()+'.png'});
   await page.click('[data-filter=changed]');
   assert.equal(await page.locator('#body tr').count(),2);
   const data={before:'ID,Part,Value,Note\n01,A,"x,y",old\n01,B,3,n\n02,A,2,n',
    after:'Part,ID,Note,Value\nA,01,"<b>\nnew",\nB,01,n,3\nA,03,n,9',keys:['ID','Part']};
   await page.fill('#before',data.before);await page.fill('#after',data.after);
   await page.click('#run');assert(await page.textContent('#notice'));assert(await page.isHidden('#results'));
   await page.check('#choices input[value=Part]');await page.click('#run');
   const gui=await page.evaluate(async()=>{
    Object.defineProperty(navigator,'clipboard',{value:{writeText:async text=>window.last=text}});
    document.querySelector('#copy').click();return JSON.parse(window.last);
   });
   const cli=JSON.parse(exec(bin,['--table-compare',JSON.stringify(data)]));
   assert.deepEqual(gui.changes,cli.changes);assert.deepEqual(gui.summary,cli.summary);
   assert.equal(await page.locator('#body b').count(),0);
   assert.equal(await page.locator('#body tr').count(),6);
   await page.check('#custom');await page.click('#run');
   assert(await page.isHidden('#results'));
   assert.equal(await page.locator('#fields input').count(),2);
   await page.check('#fields input[value=Value]');
   const after=data.after.replace('Note','Export');
   await page.fill('#after',after);await page.click('#run');
   assert.equal(await page.locator('#fields input').count(),1);
   await page.click('#copy');
   const selected=await page.evaluate(()=>JSON.parse(window.last));
   const projected=JSON.parse(exec(bin,['--table-compare',JSON.stringify({...data,after,compare_columns:['Value']})]));
   for(const k of ['columns','summary','changes','keys'])assert.deepEqual(selected[k],projected[k]);
   assert(!JSON.stringify(selected).includes('<b>'));
   assert.equal(await page.locator('#body tr').count(),3);
   if(process.argv[3]&&locale==='zh-TW')await page.screenshot({path:process.argv[3]+'/'+engine.name()+'-scope.png'});
   await page.setViewportSize({width:360,height:680});
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
   await page.click('#swap');assert.equal(await page.inputValue('#after'),data.before);
   assert(await page.isChecked('#fields input[value=Value]'));
   await page.uncheck('#custom');await page.click('#run');
   assert(await page.isHidden('#results'));assert(await page.textContent('#notice'));
   await page.click('#clear');await page.selectOption('#format','tsv');
   await page.fill('#before','ID\tQty');
   await page.fill('#after','ID\tQty\n'+Array.from({length:23},(_,i)=>i+'\t3').join('\n'));
   await page.click('#run');await page.click('#next');
   assert.equal(await page.textContent('#count'),'21–23 / 23');
   await page.setViewportSize({width:360,height:680});
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
   assert(await page.isHidden('#byField'));
   await page.fill('#before','ID\tQty\tMemo\n'+Array.from({length:23},(_,i)=>i+'\t2\tA').join('\n'));
   await page.fill('#after','ID\tQty\tMemo\n'+Array.from({length:23},(_,i)=>i+'\t3\t'+(i===22?'B':'A')).join('\n'));
   await page.click('#run');await page.click('#next');
   assert.deepEqual(await page.locator('#breakdown b').allTextContents(),['23','1']);
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
   const memo='#breakdown button[title=Memo]';
   await page.click(memo);
   assert.equal(await page.textContent('#count'),'1–1 / 1');
   assert.equal(await page.locator('#body .highlight').count(),1);
   await page.click('#copy');
   const focused=await page.evaluate(()=>JSON.parse(window.last));
   assert.equal(focused.changed_column,'Memo');
   assert.deepEqual(focused.changed_counts,[0,23,1]);
   assert.deepEqual(focused.changes.map(r=>r.fields),[['Qty','Memo']]);
   await page.evaluate(()=>{
    window.webkit={messageHandlers:{documentEditor:{postMessage:async msg=>{window.nativeCopy=msg;return 'OK'}}}};
   });
   await page.click('#copy');
   assert.equal(await page.evaluate(()=>window.nativeCopy),'clip\n'+JSON.stringify(focused));
   await page.evaluate(()=>{window.webkit.messageHandlers.documentEditor.postMessage=async()=>'E'});
   await page.click('#copy');assert(await page.isVisible('#out'));
   assert.deepEqual(JSON.parse(await page.inputValue('#out')),focused);
   await page.click(memo);
   assert.equal(await page.textContent('#count'),'1–20 / 23');
   await page.click(memo);await page.click('[data-filter=all]');
   assert.equal(await page.getAttribute(memo,'aria-pressed'),'false');
   await page.click('#clear');assert.equal(await page.locator('#breakdown button').count(),0);
   const money={format:'tsv',keys:['ID'],tolerances:{Price:'0.01',Qty:'0'},
    before:'ID\tPrice\tQty\n01\t9007199254740993.00\t03\n1\t-0.005\t2\n2\t0.01\t\n3\tN/A\t4',
    after:'Qty\tID\tPrice\n3\t01\t9007199254740993.01\n2\t1\t+0.005\n0\t2\t0.020000000001\n4\t3\t'};
   await page.fill('#before',money.before);await page.fill('#after',money.after);
   await page.check('#numeric');
   const price='#limits input[data-column=Price]';
   assert.equal(await page.locator('#limits input').count(),2);
   await page.fill(price,'-1');await page.click('#run');
   assert(await page.isHidden('#results'));assert(await page.textContent('#notice'));
   await page.fill(price,'0.01');await page.fill('#limits input[data-column=Qty]','0');
   await page.click('#run');await page.click('#copy');
   const actual=JSON.parse(await page.inputValue('#out'));
   const wanted=JSON.parse(exec(bin,['--table-compare',JSON.stringify(money)]));
   for(const k of ['columns','tolerances','changes','summary','changed_counts'])assert.deepEqual(actual[k],wanted[k]);
   assert.equal(actual.summary.unchanged,2);
   assert(await page.locator(".scroll").evaluate(el=>el.scrollWidth<=el.clientWidth));
   assert(await page.locator("#body tr").evaluateAll(rows=>rows.every(row=>{
    const [field,before,after]=Array.from(row.cells).slice(-3).map(c=>c.getBoundingClientRect());
    return field.top===before.top && before.top===after.top && field.right<=before.left+1 && before.right<=after.left+1;
   })));
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
   if(process.argv[3]&&locale==='zh-TW')await page.screenshot({path:process.argv[3]+'/'+engine.name()+'-precision.png',fullPage:true});
   await page.click('#swap');assert.equal(await page.inputValue(price),'0.01');
   await page.fill(price,'0');assert(await page.isHidden('#results'));
   await page.check('#choices input[value=Price]');assert.equal(await page.locator(price).count(),0);
   await page.click('#clear');assert(await page.isHidden('#limits'));
   assert.deepEqual(errors,[]);
   await page.close();
   console.log(engine.name(),locale,'組合識別、引號換行、多欄異動、分頁及窄視窗通過');
   }
  }finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
