'use strict';
const {chromium,webkit}=require('playwright');
const {execFileSync}=require('node:child_process');
const fs=require('node:fs');
const {gzipSync}=require('node:zlib');
const assert=require('node:assert/strict');
const app=process.argv[2];
const directory=process.argv[3];
const events=execFileSync('python3',['-B','-c','from usage_events_smoke import fixture; print(fixture(),end="")'],{cwd:__dirname});
const pkg=app==='source'?{html:fs.readFileSync('apps/usage-report/index.html'),script:fs.readFileSync('apps/usage-report/app.js')}:
 JSON.parse(JSON.parse(execFileSync(app,['--bundled-apps-json'],{maxBuffer:32<<20})).find(p=>p.id==='development.usage-report').package).view;
async function run(engine){
 const browser=await engine.launch(engine===webkit&&process.env.WEBKIT_BIN?{executablePath:process.env.WEBKIT_BIN}:{});
 try{
  for(const locale of ['zh-TW','en-US','ja-JP','ko-KR']){
   const page=await browser.newPage({locale,viewport:{width:1040,height:805}});
   const errors=[],urls=[];
   page.setDefaultTimeout(8000);
   page.on('pageerror',e=>errors.push(e.message));
   await page.route('**/*',r=>{
    const path=new URL(r.request().url()).pathname;
    urls.push(path);
    return r.fulfill(path==='/app.js'?{body:pkg.script,contentType:'text/javascript; charset=utf-8'}:{body:pkg.html,contentType:'text/html; charset=utf-8'});
   });
   await page.goto('https://usage.test/');
   await page.evaluate(()=>Object.defineProperty(navigator,'clipboard',{value:{writeText:s=>window.tsv=s}}));
   await page.click('#demo');
   await page.click('#mode');
   assert.equal(await page.isVisible('#data'),false);
   assert.equal(await page.isVisible('#file'),true);
   await page.setInputFiles('#file',{name:'demo.jsonl',mimeType:'text/plain',buffer:events});
   await page.waitForFunction(()=>document.querySelector('#sum').textContent==='103');
   assert.match(await page.textContent('#logStatus'),/14.*6.*2/);
   assert.equal(await page.locator('#rows tr').count(),3);
   assert.equal(await page.inputValue('#events'),'');
   assert.equal(await page.isChecked('#group'),true);
   assert.equal(await page.isDisabled('#group'),true);
   assert(!(await page.textContent('body')).includes('secret'));
   assert.equal(await page.textContent('#fileName'),'demo.jsonl');
   if(await page.evaluate(()=>typeof DecompressionStream==='function')){
    const packed=gzipSync(events);
    await page.setInputFiles('#file',{name:'usage.jsonl.gz',mimeType:'application/gzip',buffer:packed});
    await page.waitForFunction(()=>document.querySelector('#sum').textContent==='103');
    assert.equal(await page.textContent('#fileName'),'usage.jsonl.gz');
    assert.match(await page.textContent('#logStatus'),/14.*6.*2/);
    console.log(engine.name(),locale,'壓縮日誌通過');
   }
   if(await page.isChecked('#compare'))await page.click('#compare');
   await page.click('#copy');
   const table=await page.evaluate(()=>window.tsv);
   assert.match(table,/85.*18.*103/);
   assert(!table.includes('secret'));
   if(directory&&engine===webkit&&locale==='zh-TW'){
    await page.screenshot({path:directory+'/用量日誌.png',fullPage:true});
   }
   await page.click('#costTitle');
   for(const [field,rate] of Object.entries({billInput:'2',billCached:'1',billOutput:'5',budget:'0.05'}))await page.fill('#'+field,rate);
   await page.click('#apply');
   assert.equal(await page.textContent('#lower'),'0.000223');
   assert.equal(await page.textContent('#upper'),'0.000241');
   assert.equal(await page.getAttribute('#decision','data-status'),'within');
   await page.click('#costTitle');
   await page.setViewportSize({width:390,height:844});
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
   if(directory&&engine===webkit&&locale==='zh-TW')await page.screenshot({path:directory+'/窄視窗.png',fullPage:true});
   await page.fill('#events',events.toString());
   await page.click('#analyze');
   await page.waitForFunction(()=>document.querySelector('#sum').textContent==='103');
   await page.click('#mode');
   assert.equal(await page.isDisabled('#group'),false);
   assert.equal(await page.isChecked('#group'),false);
   assert.equal(await page.textContent('#sum'),'3,140');
   await page.click('#mode');
   await page.fill('#events','{"model":"secret","input_tokens":3,"output_tokens":4}\nnot JSON');
   await page.click('#analyze');
   await page.waitForFunction(()=>document.querySelector('#logStatus').textContent.endsWith('2'));
   assert.equal(await page.isDisabled('#copy'),true);
   assert.equal(await page.textContent('#sum'),'—');
   const format=page.locator('#eventFormat');
   assert.equal(await format.inputValue(),'mixed');
   assert.equal(await page.locator('label[for="eventFormat"]').count(),1);
   assert.equal(await format.getAttribute('aria-describedby'),'formatHelp');
   const partial='data: {"object":"chat.completion.chunk","choices":[{}],"usage":{"prompt_tokens":40,"completion_tokens":3}}';
   const combined=events.toString().replaceAll('\r\n','\n')+'\n'+partial+'\n{"type":"turn.failed"}';
   await page.fill('#events',combined);
   await format.selectOption('codex_exec');
   assert.equal(await page.inputValue('#events'),combined);
   await page.click('#analyze');
   await page.waitForFunction(()=>document.querySelector('#sum').textContent==='9,099');
   assert.match(await page.textContent('#logStatus'),/16.*15.*0.*1/);
   await format.selectOption('chat_trailer');
   assert.equal(await page.textContent('#sum'),'—');
   assert.equal(await page.isDisabled('#copy'),true);
   await page.setInputFiles('#file',{name:'stream.jsonl',mimeType:'text/plain',buffer:Buffer.from(combined)});
   await page.waitForFunction(()=>document.querySelector('#sum').textContent==='45');
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
   if(directory&&engine===webkit&&locale==='zh-TW')await page.screenshot({path:directory+'/串流結尾.png',fullPage:true});
   await format.selectOption('mixed');
   assert.equal(await page.textContent('#fileName'),'');
   if(locale==='zh-TW'){
    const header='{"text":"';
    const raw=header+'x'.repeat(131071-header.length)+'臺"}\n'+
      '{"model":"=a","input_tokens":1,"output_tokens":2}\n'.repeat(15000);
    await page.setInputFiles('#file',{name:'large.jsonl',mimeType:'text/plain',buffer:Buffer.from(raw)});
    await page.waitForFunction(()=>document.querySelector('#sum').textContent==='45,000');
    await page.click('#copy');
    assert((await page.evaluate(()=>window.tsv)).includes("'=a"));
    await page.evaluate(()=>{
      const original=Blob.prototype.arrayBuffer;
      Blob.prototype.arrayBuffer=async function(){await new Promise(r=>setTimeout(r,180));return original.call(this)};
    });
    await page.setInputFiles('#file',{name:'cancel.jsonl',mimeType:'text/plain',buffer:Buffer.from(raw)});
    await page.click('#stop');
    await page.click('#demo');
    await page.waitForTimeout(300);
    assert.equal(await page.textContent('#sum'),'3,140');
    assert.equal(await page.isVisible('#stop'),false);
    await page.click('#mode');
    await page.setInputFiles('#file',{name:'broken.jsonl.gz',mimeType:'application/gzip',buffer:gzipSync(events).subarray(0,-6)});
    await page.waitForFunction(()=>document.querySelector('#stop').hidden);
    assert.equal(await page.textContent('#sum'),'—');
    assert.equal(await page.isDisabled('#copy'),true);
   }
   assert.deepEqual(errors,[]);
   assert(urls.every(u=>['/','/app.js','/favicon.ico'].includes(u)));
   console.log(engine.name(),locale,'選檔、貼上、費用、分組、複製與窄視窗通過');
   await page.close();
  }
 }finally{await browser.close()}
}
(async()=>{for(const engine of [chromium,webkit])await run(engine)})().catch(error=>{console.error(error);process.exitCode=1});
