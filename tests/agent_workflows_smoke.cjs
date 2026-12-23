'use strict';
// 以正式的內建套件和標準輸入介面測試。模擬 WebView 的傳遞及複製，避免碰觸使用者剪貼簿。
const assert=require('node:assert/strict');
const {spawnSync}=require('node:child_process');
const {chromium,webkit}=require('playwright');
const bin=process.argv[2]||'target/debug/agenticos',dir=process.argv[3];
function run(args,input) {
  const p=spawnSync(bin,args,{encoding:'utf8',input,maxBuffer:32*1024*1024,timeout:15000});
  assert.equal(p.status,0,p.stderr);
  return p.stdout;
}
const app=JSON.parse(run(['--bundled-apps-json'])).find(a=>a.id==='development.agent-workflows');
const view=JSON.parse(app.package).view;
async function verify(engine) {
  const browser=await engine.launch(engine===webkit?{executablePath:process.env.WEBKIT_BIN}:{});
  try {
    const page=await browser.newPage({locale:'zh-TW',viewport:{width:936,height:672}});
    page.setDefaultTimeout(5000);
    const errors=[],requests=[];
    let clip='',deny=false,fixture=null,treeResult;
    const memory=process.env.MEMORY_FIXTURE&&JSON.parse(require('node:fs').readFileSync(process.env.MEMORY_FIXTURE,'utf8'));
    const io=process.env.IO_FIXTURE&&JSON.parse(require('node:fs').readFileSync(process.env.IO_FIXTURE,'utf8'));
    const space=process.env.SPACE_FIXTURE&&JSON.parse(require('node:fs').readFileSync(process.env.SPACE_FIXTURE,'utf8'));
    let spaceResult=space?.workflow;
    let ioResult=io?.workflow;
    let memoryResult=memory?.workflow;
    if(process.env.TREE_FIXTURE)fixture=JSON.parse(require('node:fs').readFileSync(process.env.TREE_FIXTURE,'utf8'));
    page.on('pageerror',err=>errors.push(err.message));
    await page.exposeFunction('native',msg=>{
      if(msg.startsWith('clip\n')) {clip=msg.slice(5);return 'OK';}
      assert(msg.startsWith('prompt\n'));
      const data=msg.slice(7);
      requests.push(JSON.parse(data));
      const req=requests.at(-1);
      if(space&&!deny&&req.params.name===space.entry.name&&req.method==='agenticos/runPrompt'){
        assert.equal(req.params.arguments.path,'/tmp/範例');
        return JSON.stringify({id:req.id,jsonrpc:'2.0',result:spaceResult});
      }
      if(io&&!deny&&req.params.name===io.entry.name&&req.method==='agenticos/runPrompt'){
        assert.equal(req.params.arguments.metric,JSON.parse(ioResult.results[0].result.stdout).sort_by);
        return JSON.stringify({id:req.id,jsonrpc:'2.0',result:ioResult});
      }
      if(memory&&!deny&&req.params.name===memory.entry.name&&req.method==='agenticos/runPrompt'){
        assert.deepEqual(req.params.arguments,{});
        return JSON.stringify({id:req.id,jsonrpc:'2.0',result:memoryResult});
      }
      if(fixture&&!deny&&req.params.name===fixture.entry.name&&req.method==='agenticos/runPrompt') {
        assert.equal(req.params.arguments.pid,String(fixture.workflow.results[0].result.pid));
        return JSON.stringify({id:req.id,jsonrpc:'2.0',result:treeResult});
      }
      const raw=run(['--local-tool','--prompt-request',...(deny?['--allow','compare_lists','--deny','compare_lists']:[])],data);
      if((!fixture&&!memory&&!io&&!space)||deny||req.method!=='prompts/list')return raw;
      const listing=JSON.parse(raw);
      for(const data of [fixture,memory,io,space]){
        if(data&&!listing.result.prompts.some(p=>p.name===data.entry.name))listing.result.prompts.unshift(data.entry);
      }
      return JSON.stringify(listing);
    });
    await page.addInitScript(()=>Object.defineProperty(window,'webkit',{value:{messageHandlers:{documentEditor:{postMessage:s=>window.native(s)}}}}));
    await page.route('**/*',route=>route.fulfill(route.request().url().endsWith('/app.js')?
      {body:view.script,contentType:'text/javascript; charset=utf-8'}:{body:view.html,contentType:'text/html; charset=utf-8'}));
    await page.goto('https://workflows.test/');
    const wait=async()=>page.waitForSelector('#detail[aria-busy="false"]');
    const click=async id=>{await page.click('#'+id);await wait();};
    await wait();
    const items=await page.locator('#list button').evaluateAll(nodes=>nodes.map(n=>n.dataset.name));
    assert(items.includes('list-reconciliation'),await page.textContent('#status'));
    for (const name of ['context-review','cashflow-review','storage-review','pivot-review','table-quality','output-review','output-regression','budget-review','aging-review','reconcile-review']) assert(items.includes(name),name);
    assert.deepEqual(requests.map(r=>r.method),['prompts/list']);
    await page.fill('#filter','compare_lists');
    assert.equal(await page.locator('#list button:visible').count(),1);
    await page.press('#filter','Enter');
    await page.fill('#filter','');
    await click('check');
    assert.equal(requests.length,1);
    await click('sample');
    await click('check');
    assert.match(await page.textContent('#status'),/通過/);
    await click('preview');
    assert.match(await page.textContent('#output'),/compare_lists/);
    await click('copy');
    assert(clip.includes('compare_lists'));
    assert(!requests.some(r=>r.method==='agenticos/runPrompt'));
    await click('run');
    await click('copy');
    assert.equal(JSON.parse(clip).results[0].result.different,3);
    assert.equal(requests.filter(r=>r.method==='agenticos/runPrompt').length,1);
    const choose=async name=>page.locator('[data-name="'+name+'"]').click();
    for(const name of items) {
      await choose(name);
      if(['context-review','cashflow-review','storage-review','pivot-review','table-quality','output-review','output-regression','budget-review','aging-review','reconcile-review'].includes(name)) assert(await page.isVisible('#sample'));
      if(!await page.isVisible('#sample')) continue;
      await click('sample');
      await click('check');
      assert.match(await page.textContent('#status'),/通過/,name+' '+await page.textContent('#status'));
      await click('run');
      assert.match(await page.textContent('#status'),/已完成/,name+' '+await page.textContent('#status'));
      if(name==='pivot-review'){
        await click('copy');
        const pivot=JSON.parse(JSON.parse(clip).results[0].result.text);
        assert.deepEqual(pivot.at(-1),['total','150','50','60','60','210','52.5']);
      }
      if(name==='context-review'){
        const view=page.locator('.context-report');
        assert.equal(await view.locator('tbody th[scope=row]').count(),4);
        assert.equal(await view.locator('th[scope=col]').count(),5);
        assert.equal(await view.locator('tr[data-plan=fits]').count(),2);
        assert.ok(await view.locator('tr[data-plan=ready]').count()>=1);
        assert.doesNotMatch(await page.textContent('#output'),/早期紀錄/);
        await click('copy');
        assert(!clip.includes('早期紀錄'));
        const comparison=JSON.parse(clip).results[0].result.comparison;
        assert.deepEqual(comparison.items.map(x=>x.budget_bytes),[4096,8192,12288,16384]);
        assert.equal(comparison.smallest_full_bytes,12288);
        for(const width of [936,360,290]){
          await page.setViewportSize({width,height:672});
          await view.scrollIntoViewIfNeeded();
          const region=view.getByRole('region',{name:'對話容量比較'});
          await region.focus();
          assert(await region.evaluate(el=>el===document.activeElement));
          assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
          if(dir)await page.screenshot({path:dir+'/'+engine.name()+'-context-'+width+'.png'});
          if(width>=360)assert(await region.evaluate(el=>el.scrollWidth<=el.clientWidth+1&&el.scrollHeight<=el.clientHeight+1));
          if(width===290){
            assert.ok(await region.evaluate(el=>el.scrollWidth>el.clientWidth));
            const header=view.locator('th[scope=row]').first();
            const x=(await header.boundingBox()).x;
            await region.evaluate(el=>{el.scrollLeft=el.scrollWidth;});
            assert(Math.abs((await header.boundingBox()).x-x)<=1);
          }
        }
        await page.setViewportSize({width:936,height:672});
        await page.fill('#arg-request',JSON.stringify({messages:[],draft:'長'.repeat(1500)}));
        assert(await page.isHidden('#result'));
        await click('run');
        assert.equal(await view.locator('tbody tr').count(),6);
        assert.match(await view.locator('.over').textContent(),/超出/);
      }
      if(name==='reconcile-review'){
        await click('copy');
        const {summary}=JSON.parse(clip).results[0].result;
        assert.equal(summary.difference,'0.00');
        assert.equal(summary.review,3);
        assert.equal(summary.absolute_difference,'20.00');
      }
      if(name==='budget-review'){
        await click('copy');
        const {summary}=JSON.parse(clip).results[0].result;
        assert.equal(summary.over_amount,'1000.00');
        assert.equal(summary.remaining,'500.00');
      }
      if(name==='aging-review'){
        await click('copy');
        const {summary}=JSON.parse(clip).results[0].result;
        assert.equal(summary.outstanding,'1750.00');
        assert.equal(summary.overdue,'900.00');
      }
      if(name==='output-regression'){
        await click('copy');
        const {comparison}=JSON.parse(clip).results[0].result;
        assert.equal(comparison.fixes,1);
        assert.equal(comparison.regressions,1);
      }
      if(name==='output-review'){
        await click('copy');
        const result=JSON.parse(clip).results[0].result;
        assert.equal(result.valid,false);
        assert.deepEqual(result.issues,[{pointer:'/編號',keyword:'minimum'}]);
      }
      if(['cashflow-review','storage-review','table-quality'].includes(name)){
        await click('copy');
        const {summary}=JSON.parse(clip).results[0].result;
        if(name==='cashflow-review')assert.equal(summary.net,'1739.50');
        else if(name==='table-quality')assert.equal(summary.invalid_rows,1);
        else assert.equal(summary.bytes,'260');
      }
    }
    if(space){
      await choose(space.entry.name);
      await page.fill('#arg-path','/tmp/範例');
      await click('run');
      const report=page.locator('.directory-space');
      const count=requests.length;
      assert.match(await report.textContent(),/略過重複硬連結 1/);
      assert.equal(await report.locator('.memory-values dd').count(),4);
      assert.equal(await report.locator('img').count(),0);
      assert.match(await report.textContent(),/<img onerror=alert\(1\)>.txt/);
      const docs=report.locator('summary').filter({hasText:'文件'});
      await docs.click();
      assert(await report.getByText('<img onerror=alert(1)>.txt',{exact:true}).isVisible());
      for(const width of [936,360,290]){
        await page.setViewportSize({width,height:760});
        await report.scrollIntoViewIfNeeded();
        assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        assert(await report.evaluate(el=>el.scrollWidth<=el.clientWidth+1));
        if(dir)await page.screenshot({path:dir+'/'+engine.name()+'-space-'+width+'.png'});
      }
      await page.setViewportSize({width:936,height:672});
      for(const [key,label] of [['period','超過 365 天'],['range','未配置空間'],['kind','硬連結']]){
        await report.locator('select').selectOption(key);
        assert((await report.innerText()).includes(label));
      }
      assert.equal(requests.length,count);
      await click('copy');
      assert.deepEqual(JSON.parse(clip),space.workflow);
      spaceResult=structuredClone(space.workflow);
      Object.assign(spaceResult.results[0].result,{read_errors:2,skipped_mounts:1,skipped_cycles:1,sizes:{buckets:[],allocated_bytes:0}});
      await click('run');
      assert.match(await report.innerText(),/讀取失敗 2，略過掛載點 1，略過循環 1/);
      await report.locator('select').selectOption('range');
      assert.match(await report.innerText(),/沒有一般檔案/);
      await page.fill('#arg-path','/new');
      assert(await page.isHidden('#result'));
    }
    if(io){
      await choose(io.entry.name);
      assert.equal(await page.inputValue('#arg-metric'),'total');
      assert.equal(await page.locator('#arg-metric option').count(),9);
      await page.selectOption('#arg-metric','logical_total');
      await click('run');
      assert.equal(await page.locator('.io-summary').count(),1);
      await click('copy');
      assert.deepEqual(JSON.parse(clip),io.workflow);
      const scan={readable:36,permission_denied:2,unavailable_or_exited:1};
      const data={sort_by:'total',first_scan:scan,second_scan:scan,compared_processes:34,active_processes:3,
        compared_rates:{unit:'B/s',read:9*1048576,write:4*1048576},processes:[
          {pid:84,name:'WebView',read_bytes_per_sec:7340032,write_bytes_per_sec:1048576,total_bytes_per_sec:8388608},
          {pid:201,name:'Chrome',read_bytes_per_sec:1048576,write_bytes_per_sec:3145728,total_bytes_per_sec:4194304},
          {pid:304,name:'agenticos',read_bytes_per_sec:1048576,write_bytes_per_sec:0,total_bytes_per_sec:1048576}
        ]};
      ioResult=structuredClone(io.workflow);
      const runIo=async()=>{
        ioResult.results[0].result.stdout=JSON.stringify(data);
        await page.selectOption('#arg-metric',data.sort_by);
        await click('run');
        return page.innerText('#output');
      };
      for(const width of [1040,360,320]){
        await page.setViewportSize({width,height:920});
        const text=await runIo();
        for(const expected of ['9 MiB/s','4 MiB/s','權限不足 2 / 2'])assert(text.includes(expected),text);
        assert.deepEqual(await page.locator('.ranking .meter i').evaluateAll(nodes=>nodes.map(n=>n.style.width)),['100%','50%','12.5%']);
        assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        if(dir&&width===1040){
          await page.locator('[aria-current]').evaluate(e=>e.scrollIntoView({block:'nearest'}));
          await page.locator('#detail').evaluate(e=>e.scrollTop=0);
          await page.screenshot({path:dir+'/'+engine.name()+'-io.png'});
        }
      }
      for(const key of ['read','write']){
        data.sort_by=key;
        data.processes.sort((a,b)=>b[key+'_bytes_per_sec']-a[key+'_bytes_per_sec']);
        await runIo();
        assert.equal(await page.locator('.ranking bdi').first().textContent(),key==='write'?'Chrome':'WebView');
      }
      data.sort_by='write_calls';
      data.compared_rates={unit:'calls/s',read:5,write:9};
      data.processes=[{pid:123,name:'<img src=x>',read_calls_per_sec:5,write_calls_per_sec:9,total_calls_per_sec:14}];
      assert((await runIo()).includes('9 次/s'));
      assert.equal(await page.locator('#output img').count(),0);
      data.processes=[];data.active_processes=0;
      assert((await runIo()).includes('沒有活動'));
      data.compared_processes=0;
      assert((await runIo()).includes('沒有可比對'));
      assert((await page.innerText('#output')).includes('未知'));
      await page.setViewportSize({width:936,height:672});
    }
    if(memory){
      await choose(memory.entry.name);
      await click('run');
      assert.equal(await page.locator('.memory-summary').count(),2);
      await click('copy');
      assert.deepEqual(JSON.parse(clip),memory.workflow);
      memoryResult=structuredClone(memory.workflow);
      const [rss,ram]=memoryResult.results.map(r=>r.result);
      const change={first_readable:28,second_readable:29,compared:27,elapsed_ms:1010,increased:2,decreased:1,
        largest_increases:[{pid:84,name:'WebView',delta_kib:16384,rss_kib:122880},
          {pid:203,name:'agenticos-agent',delta_kib:2048,rss_kib:46080}],
        largest_decreases:[{pid:148,name:'Chrome',delta_kib:-8192,rss_kib:327680}]};
      rss.stdout=JSON.stringify(change);
      ram.stdout=JSON.stringify({used_bytes:1610612736,total_bytes:2147483648,available_bytes:536870912,
        pressure:{some:{avg10:0},full:{avg10:null}}});
      for(const width of [1040,360,320]){
        await page.setViewportSize({width,height:1080});
        await click('run');
        const text=await page.innerText('#output');
        for(const label of ['+16 MiB','−8 MiB','部分工作 0.00%','全部工作 未知'])assert(text.includes(label),text);
        assert.deepEqual(await page.locator('.ranking .meter i').evaluateAll(nodes=>nodes.map(n=>n.style.width)),['100%','12.5%','50%']);
        assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        if(dir&&width===1040){
          await page.locator('#detail').evaluate(el=>el.scrollTo(0,0));
          await page.locator('[aria-current]').evaluate(e=>e.scrollIntoView({block:'nearest'}));
          await page.screenshot({path:dir+'/'+engine.name()+'-memory.png'});
        }
      }
      change.largest_increases[0].name='<img src=x>';
      rss.stdout=JSON.stringify(change);
      await click('run');
      assert.equal(await page.locator('#output img').count(),0);
      for(const compared of [0,10]){
        rss.stdout=JSON.stringify({...change,increased:0,decreased:0,compared,largest_increases:[],largest_decreases:[]});
        await click('run');
        assert((await page.innerText('#output')).includes(compared?'均無變化':'沒有可比對'));
      }
      await page.setViewportSize({width:936,height:672});
    }
    // 可在非 Linux 的 WebView 重播隔離客體實際取得的程序快照。
    if(fixture){
      await choose(fixture.entry.name);
      const tree=fixture.workflow.results[0].result;
      await page.fill('#arg-pid',String(tree.pid));
      for(const width of [936,671,360,320]){
        await page.setViewportSize({width,height:720});
        treeResult=fixture.workflow;
        await click('run');
        assert.equal(await page.locator('.ranking tbody th[scope=row]').count(),tree.top.length);
        assert.equal(await page.locator('.ranking thead th[scope=col]').count(),3);
        assert.equal(await page.locator('.ranking tbody .meter[aria-hidden=true]').count(),tree.top.length);
        assert.equal(await page.locator('.ranking .meter i').first().evaluate(el=>el.style.width),'100%');
        assert((await page.innerText('.ranking caption')).includes(String(tree.pid)));
        assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth&&
          Array.from(document.querySelectorAll('.ranking :is(th,td),#output,dd')).every(n=>n.scrollWidth<=n.clientWidth+1)));
        await click('copy');
        assert.deepEqual(JSON.parse(clip),treeResult);
        if(width===936&&dir){
          await page.locator('[aria-current]').evaluate(e=>e.scrollIntoView({block:'nearest'}));
          await page.screenshot({path:dir+'/'+engine.name()+'-tree.png'});
        }
      }
      await page.emulateMedia({colorScheme:'dark'});
      await page.setViewportSize({width:940,height:700});
      treeResult=fixture.partial;
      await click('run');
      assert.match(await page.innerText('.coverage'),/1 個程序無法讀取/);
      assert.match(await page.innerText('.memory-values'),/4 \/ 5/);
      if(dir)await page.screenshot({path:dir+'/'+engine.name()+'-tree-partial.png'});
      treeResult={results:[{name:'process_tree_memory',result:fixture.empty}]};
      await click('run');
      assert.match(await page.innerText('.coverage'),/無可用資料/);
      assert.equal(await page.locator('.ranking').count(),0);
      assert.equal(await page.locator('.memory-values dd').first().innerText(),'—');
      treeResult=structuredClone(fixture.workflow);
      treeResult.results[0].result.top[0].name='<img src=x>';
      await click('run');
      assert.equal(await page.locator('.ranking img').count(),0);
      await page.emulateMedia({colorScheme:'light'});
      const ram={used_bytes:1536*1024*1024,total_bytes:2*1024*1024*1024,available_bytes:512*1024*1024,
                 available_estimated:true,swap:{used_bytes:0,total_bytes:1024*1024*1024}};
      treeResult={results:[{name:'memory_status',result:{stdout:JSON.stringify(ram),exit_code:0}}]};
      await click('run');
      const summary=await page.innerText('.memory-summary');
      for(const text of ['75.0%','1.5 GiB','估計可用','512 MiB','交換空間已用 0 KiB'])assert(summary.includes(text),text);
      assert.equal(await page.locator('.memory-summary .meter i').evaluate(el=>el.style.width),'75%');
    }
    await choose('score-target');
    await click('run');
    assert.match(await page.textContent('#output dl'),/77\.34/);
    await page.evaluate(()=>document.getElementById('detail').scrollTo(0,0));
    if(dir&&engine===chromium) {
      await page.setViewportSize({width:1040,height:843});
      await page.locator('[aria-current]').evaluate(button=>button.scrollIntoView({block:'nearest'}));
      await page.screenshot({path:dir+'/workflows.png'});
    }
    await choose('list-reconciliation');
    assert.match(await page.inputValue('#arg-left'),/A-102/);
    for(const width of [671,360,936]) {
      await page.setViewportSize({width,height:672});
      await click('run');
      assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth && document.getElementById('detail').scrollWidth<=document.getElementById('detail').clientWidth));
    }
    await page.fill('#arg-left','<img src=x onerror=alert(1)>');
    await click('run');
    assert.equal(await page.locator('#output img').count(),0);
    assert((await page.textContent('#output')).includes('<img'));
    await page.fill('#arg-left','測'.repeat(11000));
    const before=requests.length;
    await click('check');
    assert.equal(before,requests.length);
    assert.match(await page.textContent('#status'),/32 KiB/);
    await click('reset');
    assert.equal(await page.inputValue('#arg-left'),'');
    await click('sample');
    deny=true;
    await click('run');
    assert.equal(await page.getAttribute('#status','data-kind'),'error');
    await click('reload');
    assert.equal(await page.isVisible('form'),false);
    assert.deepEqual(errors,[]);
    console.log(engine.name(),items.length,'個範本，預覽、預檢、執行、剪貼簿、草稿、權限變更和窄視窗通過');
  } finally { await browser.close(); }
}
(async()=>{for(const engine of [chromium,webkit]) await verify(engine);})().catch(e=>{console.error(e);process.exitCode=1;});
