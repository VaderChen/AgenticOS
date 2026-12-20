'use strict';
const {chromium,webkit}=require('playwright-core');
const assert=require('node:assert/strict'), {execFileSync:exec}=require('node:child_process');
const bin=process.argv[2];
const catalog=JSON.parse(exec(bin,['--bundled-apps-json'],{maxBuffer:32<<20}));
const view=JSON.parse(catalog.find(a=>a.id==='development.frame-report').package).view;
const digest=require('node:crypto').createHash('sha256').update(JSON.stringify(view)).digest('hex');
const updates=require('node:fs').readFileSync('apps/bundled-view-updates.tsv','utf8').split('\n')
 .filter(row=>row.startsWith('development.frame-report\t'));
assert(updates.length&&updates.every(row=>row.endsWith('\t'+digest)));
(async()=>{
 for(const engine of [chromium,webkit]){
  const browser=await engine.launch(engine===webkit?{executablePath:process.env.GAMES_WEBKIT_BIN}:{});
  try{
   const page=await browser.newPage({locale:'zh-TW',viewport:{width:940,height:670}});
   page.setDefaultTimeout(8000);
   const errors=[];page.on('pageerror',e=>errors.push(e.message));
   await page.route('**/*',r=>r.fulfill(r.request().url().endsWith('/app.js')?
    {body:view.script,contentType:'text/javascript; charset=utf-8'}:{body:view.html,contentType:'text/html; charset=utf-8'}));
   await page.goto('https://frame.test/');
   assert.equal(await page.textContent('#over'),'5 / 72');
   assert(await page.isHidden('#desktop'));assert(await page.isHidden('#transfer'));
   assert.equal(await page.locator('#intervals button').count(),3);
   await page.setViewportSize({width:360,height:640});
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
   await page.setViewportSize({width:940,height:670});
   await page.locator('#intervals button').first().click();
   assert.equal(await page.inputValue('#cursor'),'38');
   assert.equal(await page.textContent('#intervals button[aria-pressed=true]'),'#36–38  +47.02 ms');
   await page.locator('#cursor').press('ArrowRight');
   assert.equal(await page.locator('#intervals button[aria-pressed=true]').count(),0);
   const pair={source:'webview_interval',refresh_millihertz:0,samples_us:[30000,29000,16000,14000,27000]};
   await page.fill('#data',JSON.stringify(pair));await page.click('#analyze');
   assert.equal(await page.inputValue('#cursor'),'1');
   await page.click('#jump-pair');
   assert.equal(await page.inputValue('#cursor'),'3');
   assert.match(await page.textContent('#pair'),/#2 → #3.*-13.00 ms/);
   assert.equal(await page.getAttribute('#jump-pair','aria-pressed'),'true');
   await page.locator('#cursor').press('ArrowRight');
   assert.equal(await page.getAttribute('#jump-pair','aria-pressed'),'false');
   await page.fill('#data',JSON.stringify({...pair,samples_us:[42]}));await page.click('#analyze');
   assert(await page.isHidden('#variation'));
   // 第 1、2 筆都在門檻上，只選較早的第 1 筆。第 4 筆一定納入。
   const tied={...pair,samples_us:[19999,19999,0,20000,...Array(17).fill(0)]};
   await page.fill('#data',JSON.stringify(tied));await page.click('#analyze');
   assert.match(await page.textContent('#slowest'),/最慢 5% 平均 · 20.00 ms/);
   assert.deepEqual(await page.evaluate(v=>window.analyze(v).slowest_5pct,tied),{count:2,mean_us:20000,cutoff_us:19999});
   for(const step of ['1','4','1']){
    await page.click('#slowest');assert.equal(await page.inputValue('#cursor'),step);
    assert.equal(await page.getAttribute('#slowest','aria-pressed'),'true');
   }
   await page.locator('#cursor').press('ArrowRight');
   assert.equal(await page.getAttribute('#slowest','aria-pressed'),'false');
   const edges={source:'desktop_submit',refresh_millihertz:60000,samples_us:[16666,16667,33333,33334,50000,50001]};
   await page.fill('#data',JSON.stringify(edges));await page.click('#analyze');
   const buttons=page.locator('#periods button');
   assert.equal(await buttons.count(),4);
   assert.deepEqual(await page.evaluate(input=>window.analyze(input).period_counts,edges),[1,2,2,1]);
   for(const [index,pos] of [[1,2],[1,3],[1,2],[2,4],[2,5],[3,6],[0,1]]){
    await buttons.nth(index).click();
    assert.equal(await page.inputValue('#cursor'),String(pos));
    assert.equal(await buttons.nth(index).getAttribute('aria-current'),'true');
   }
   await page.selectOption('#hz','120');
   assert(await buttons.first().isDisabled());
   for(const r of [0,60000]){
    const input={source:'desktop_submit',refresh_millihertz:r,samples_us:[...Array(1023).fill([16667,16666]).flat(),86400000000,86400000000]};
    await page.fill('#data',JSON.stringify(input));await page.click('#analyze');
    assert.equal(await page.locator('#intervals button').count(),r?5:0);
    assert.equal(await page.isHidden('#periods'),!r);
    // 大量樣本重畫時，顏色查詢次數不隨取樣數增長。
    const reads=await page.evaluate(()=>{
     const proto=CSSStyleDeclaration.prototype,read=proto.getPropertyValue;
     let calls=0;
     try{
      proto.getPropertyValue=function(key){calls++;return read.call(this,key)};
      document.getElementById('cursor').dispatchEvent(new Event('input'));
     }finally{proto.getPropertyValue=read}
     return calls;
    });
    assert(reads<20);
    const parsed=await page.evaluate(input=>window.analyze(input),input);
    assert.deepEqual(parsed,JSON.parse(exec(bin,['--frame-report','-'],{input:JSON.stringify(input)})));
   }
   await page.addInitScript(()=>{
    window.webkit={messageHandlers:{documentEditor:{postMessage:async cmd=>{
     if(cmd.startsWith('clip\n')){window.saved=JSON.parse(cmd.slice(5));return 'OK'}
     if(cmd==='frame-transfer'&&!window.deny){
      const browser_state=window.state||'sampled';
      return JSON.stringify({browser_state,webview:{elapsed_ms:1003,visible_end:2,attached_end:3,dma_imports:37,dma_rejections:1,raw_frames:4,rle_frames:0,delta_frames:2,cpu_payload_bytes:2048,decode_buffer_bytes_end:4194304,
        ...(window.legacy?{}:{cpu_full_frame_bytes:8192,cpu_saved_bytes:6144,row_delta_frames:1,row_delta_bytes:512,
         hidden_canvas_bytes_start:0,reclaimed_canvas_bytes_start:0,reclaimed_canvas_bps_start:null,
         hidden_canvas_bytes_end:4194304,reclaimed_canvas_bytes_end:window.badMemory?8388608:3145728,reclaimed_canvas_bps_end:7500})},
       browser:browser_state==='sampled'?{app:'Chrome',elapsed_ms:1001,visible_end:true,update_batches:15,redraw_notifications:13,
        updated_pixels:3000000,frame_buffer_bytes_end:4194304,previous_frame_bytes_end:2097152,scratch_bytes_end:0,
        ...(window.legacy?{}:{hidden_canvas_bytes_start:6291456,reclaimed_canvas_bytes_start:4194304,
         hidden_canvas_bytes_end:0,reclaimed_canvas_bytes_end:0})}:null});
     }
     if(cmd!=='frame-samples'||window.deny)return 'E\tunavailable';
     return JSON.stringify({source:'desktop_submit',refresh_millihertz:59940,samples_us:[1150,16700,29400,7000]});
    }}}};
   });
   await page.reload();
   await page.click('#desktop');
   assert.equal(await page.textContent('#over'),'2 / 4');
   assert.equal(await page.inputValue('#hz'),'59.94');
   assert.equal(await page.textContent('#source'),'桌面合成至送出');
   await page.click('#copy');
   const actual=await page.evaluate(()=>window.saved);
   assert.deepEqual(actual,JSON.parse(exec(bin,['--frame-report','-'],{input:JSON.stringify(actual)})));
   await page.click('#pin');
   assert.match(await page.textContent('#basis'),/59.94 Hz/);
   const next={source:'desktop_submit',refresh_millihertz:59940,samples_us:[2100,5300,12000,18000,21000]};
   await page.fill('#data',JSON.stringify(next));assert(await page.isDisabled('#pin'));
   await page.click('#analyze');await page.click('#copy');
   const compared=await page.evaluate(()=>window.saved);
   assert.deepEqual(compared,JSON.parse(exec(bin,['--frame-report','-'],{input:JSON.stringify(compared)})));
   assert.deepEqual(await page.locator('#changes strong').allTextContents(),['+5.00 ms','-8.40 ms','-8.40 ms','-8.40 ms','-8.40 ms','-15.70 ms','-10.00 百分點']);
   if(process.argv[3])await page.screenshot({path:process.argv[3]+'/'+engine.name()+'-baseline.png',fullPage:true});
   await page.selectOption('#hz','60');assert(await page.isHidden('#changes'));
   assert.match(await page.textContent('#basis'),/無法比較/);
   await page.click('#demo');assert(await page.isHidden('#changes'));
   await page.fill('#data',JSON.stringify(compared));await page.click('#analyze');
   assert(await page.isVisible('#changes'));
   await page.setViewportSize({width:350,height:640});
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
   await page.setViewportSize({width:940,height:670});
   await page.click('#forget');await page.click('#copy');
   assert(!await page.evaluate(()=>window.saved.comparison));
   await page.click('#desktop');
   await page.click('#measure');
   assert.deepEqual(await page.locator('#channels dd').allTextContents(),['2 / 3','37 / 1','6 / 2','2.0 KiB','1 / 512 B','6.0 KiB · 75.0%','4.00 MiB','15 / 13','3,000,000','6.00 MiB','0 B']);
   await page.click('#transferCopy');
   assert.equal(await page.evaluate(()=>window.saved.browser.app),'Chrome');
   assert.equal(await page.evaluate(()=>window.saved.webview.reclaimed_canvas_bps_end),7500);
   assert.deepEqual(await page.locator('.canvasMemory meter').evaluateAll(nodes=>nodes.map(n=>[n.value,n.max])),
                    [[3145728,4194304],[4194304,6291456]]);
   assert.match(await page.textContent('#channels'),/75\.00%保留 1\.00 MiB/);
   assert.match(await page.textContent('#channels'),/66\.67%保留 2\.00 MiB/);
   assert.equal(await page.getByText('無背景畫布',{exact:true}).count(),2);
   if(process.argv[3])await page.screenshot({path:process.argv[3]+'/'+engine.name()+'-render.png',fullPage:true});
   await page.setViewportSize({width:350,height:640});
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
   await page.setViewportSize({width:940,height:670});
   await page.evaluate(()=>{window.badMemory=true});
   await page.click('#measure');
   assert.match(await page.textContent('#transferNote'),/無法取樣/);
   assert.equal(await page.locator('.canvasMemory meter').count(),2);
   await page.evaluate(()=>{window.legacy=true;window.badMemory=false});
   await page.click('#measure');
   assert.equal(await page.locator('.canvasMemory').count(),0);
   assert.deepEqual(await page.locator('#channels dd').allTextContents(),['2 / 3','37 / 1','6 / 2','2.0 KiB','4.00 MiB','15 / 13','3,000,000','6.00 MiB','0 B']);
   await page.evaluate(()=>{window.deny=true});
   await page.click('#measure');
   assert.match(await page.textContent('#transferNote'),/無法取樣/);
   assert.match(await page.textContent('#channels'),/Chrome/);
   const previous=await page.inputValue('#data');
   await page.click('#desktop');
   assert.equal(await page.inputValue('#data'),previous);
   assert.match(await page.textContent('#notice'),/暫時無法/);
   for(const state of ['unavailable','changed']){
    await page.evaluate(state=>{window.state=state;window.deny=false},state);
    await page.click('#measure');
    assert.match(await page.textContent('#channels'),state==='changed'?/工作階段已變更/:/尚無可取樣/);
    assert.equal(await page.locator('#channels dd').count(),5);
   }
   await page.click('#desktop');
   if(process.argv[3])await page.screenshot({path:process.argv[3]+'/'+engine.name()+'.png'});
   await page.fill('#data','{}');await page.click('#analyze');
   assert(await page.isDisabled('#copy'));assert(await page.isHidden('#intervals'));
   await page.click('#demo');await page.selectOption('#hz','120');
   assert.equal(await page.textContent('#over'),'72 / 72');
   await page.setViewportSize({width:360,height:640});
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
   await page.click('#record');assert(await page.isDisabled('#desktop'));await page.click('#record');
   assert(!await page.isDisabled('#demo'));
   await page.click('#record');await page.waitForFunction(()=>!document.querySelector('#demo').disabled);
   const report=await page.evaluate(()=>JSON.parse(JSON.stringify(window.analyze(JSON.parse(document.querySelector('#data').value)))));
   assert(report.count>10&&report.source==='webview_interval');
   assert.deepEqual(report,JSON.parse(exec(bin,['--frame-report','-'],{input:JSON.stringify(report)})));
   assert.deepEqual(errors,[]);
   console.log(engine.name(),report.count,'畫格取樣、重算、取消及窄視窗通過');
  }finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
