const assert=require("node:assert/strict"),{execFileSync,spawnSync}=require("node:child_process");
const {chromium,webkit}=require("playwright");
const bin=process.argv[2];
function run(args,input){return execFileSync(bin,args,{input,encoding:"utf8",maxBuffer:32*1024*1024})}
const pkg=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="office.list-compare").package);
const req={left:"id\tname\n1\t甲\n2\t甲\n3\tB",right:"甲\nb\nc",left_header:true,left_column:2,ignore_case:true};
const name="compare_lists",args={request:JSON.stringify(req)};
const result=JSON.parse(run(["--compare-lists","-"],args.request));
assert.deepEqual(result.totals,[3,3]);
assert.equal(result.both,2);
assert.deepEqual(result.items[0].lines,[[2,3],[1]]);
assert.equal(result.different,2);
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify(args)])),result);
const query=JSON.parse(run(["--find-tools","app:清單核對","--json"]));
assert(query.matches.some(x=>x.tool.name===name));
const multi={left:"訂單\t品號\n101\t AB \n101\tAB\n10\t1AB\n102\t=Q\n102\t ",right:"ab\t101\n1AB\t10\nCD\t101",left_columns:[1,2],right_columns:[2,1],left_header:true,ignore_case:true};
const multiArgs={request:JSON.stringify(multi)};
const combined=JSON.parse(run(["--compare-lists","-"],multiArgs.request));
assert.deepEqual(combined.totals,[4,3]);
assert.deepEqual(combined.skipped,[1,0]);
assert.equal(combined.unique,4);
assert.equal(combined.both,2);
assert.deepEqual(combined.items[0],{value:"101\tAB",parts:["101","AB"],counts:[2,1],lines:[[2,3],[1]]});
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify(multiArgs)])),combined);
for(const bad of [{left_columns:[1]},{left_column:1},{left_columns:[2,2]},{left_columns:[]},{left_columns:[1,3]},{right_columns:[1,0]}]){
  assert.equal(spawnSync(bin,["--compare-lists",JSON.stringify({...multi,...bad})]).status,1);
}
const gap={left:"A\nB\nB\nB\nC",right:"B\nD\nD\nD\nD",largest_gap_first:true};
const getGap=opts=>JSON.parse(run(["--compare-lists","-"],JSON.stringify({...gap,...opts})));
const ranked=getGap({});
assert.deepEqual(ranked.unmatched,[4,4]);
assert.deepEqual(ranked.items.map(x=>x.value),["D","B","A","C"]);
assert.deepEqual(getGap({filter:"left_more"}).items.map(x=>x.value),["B","A","C"]);
assert.deepEqual(getGap({filter:"right_more"}).items.map(x=>x.value),["D"]);
assert.equal(getGap({limit:2}).next_offset,2);
assert.deepEqual(getGap({offset:2}).items,ranked.items.slice(2));
const sharedChecks=["equal","both_different"].map((filter,i)=>{
 const input={request:JSON.stringify({...multi,filter})};
 const output=JSON.parse(run(["--compare-lists","-"],input.request));
 assert.deepEqual(output.items,[combined.items[i?0:1]]);
 assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify(input)])),output);
 return [input,output];
});
const extraArgs={request:JSON.stringify({...multi,filter:"unmatched"})};
const extra=JSON.parse(run(["--compare-lists","-"],extraArgs.request));
assert.deepEqual(extra.items.map(x=>x.unmatched_lines),[[[3],[]],[[5],[]],[[],[3]]]);
assert.deepEqual(extra.items[0].lines,[[2,3],[1]]);
for(const [requestArgs,expected] of [[extraArgs,extra],...sharedChecks,[args,result],[multiArgs,combined],[{request:JSON.stringify(gap)},ranked]])
for(const deferred of [false,true]){
 const params={name,arguments:requestArgs};
 const msgs=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"},{method:"tools/call",id:2,params:deferred?{name:"agenticos.call",arguments:params}:params}];
 const reply=run(["--mcp","--allow",name,...(deferred?["--defer-tools"]:[])],msgs.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n");
 assert.deepEqual(JSON.parse(reply.trim().split("\n").pop()).result.structuredContent,expected);
}
(async()=>{for(const engine of [chromium,webkit]){
 const b=await engine.launch(engine===webkit?{executablePath:process.env.WEBKIT_BIN}:{});
 try{for(const locale of ["zh-TW","en","ja","ko"]){
  const page=await b.newPage({locale,viewport:{width:800,height:600}});
  page.setDefaultTimeout(3000);
  const errors=[];page.on("pageerror",e=>errors.push(e.message));
  await page.route("**/*",route=>route.fulfill(route.request().url().endsWith("/app.js")?{body:pkg.view.script,contentType:"text/javascript; charset=utf-8"}:{body:pkg.view.html,contentType:"text/html; charset=utf-8"}));
  await page.goto("https://compare.test/");
  await page.locator('textarea').first().fill(gap.left);
  await page.locator('textarea').last().fill(gap.right);
  await page.waitForFunction(()=>document.querySelector('#status').textContent.endsWith('A 4 / B 4'));
  const keys=()=>page.locator('tbody th').allTextContents();
  await page.evaluate(()=>Object.defineProperty(navigator,'clipboard',{value:{writeText:text=>window.exported=text}}));
  await page.check('#gap');
  assert.equal(await page.locator('tbody tr').first().locator('td').last().innerText(),'-4');
  await page.click('#copy');
  assert.match(await page.evaluate(()=>window.exported),/\t-4\n/);
  assert.match(await page.locator('#status').innerText(),/A 4 \/ B 4/);
  assert.deepEqual(await keys(),['D','B','A','C']);
  if(process.env.LIST_GAP_PREVIEW && engine===chromium && locale==='zh-TW') await page.screenshot({path:process.env.LIST_GAP_PREVIEW,fullPage:true});
  await page.selectOption('#filter',{index:6});
  assert.deepEqual(await keys(),['B','A','C']);
  await page.selectOption('#filter',{index:7});
  assert.deepEqual(await keys(),['D']);
  await page.uncheck('#gap');
  await page.selectOption('#filter',{index:0});
  assert.deepEqual(await keys(),['A','B','C','D']);
  await page.click('#demo');
  assert.equal(await page.locator('tbody tr').count(),4);
  await page.selectOption('#filter',{index:5});
  assert.equal(await page.locator('tbody th').innerText(),'B02');
  await page.click('#swap');
  assert.equal(await page.locator('tbody td').nth(1).innerText(),'2');
  await page.click('#reset');
  for(const [i,key] of ['left','right'].entries()){
    const panel=page.locator('section').nth(i);
    await panel.locator('textarea').fill(multi[key]);
    await panel.locator('input[type=text]').fill(multi[key+'_columns'].join('，'));
    if(!i) await panel.locator('input[type=checkbox]').check();
  }
  await page.check('#fold');
  await page.waitForFunction(()=>document.querySelectorAll('tbody tr').length===4 && document.querySelectorAll('thead th').length===6);
  assert.deepEqual(await page.locator('tbody tr').first().locator('th,td').allTextContents(),['101','AB','2','1','2,3','1']);
  await page.click('#copy');
  assert.match(await page.evaluate(()=>window.exported),/102\t'=Q\t1\t0/);
  if(process.env.LIST_SCREENSHOT && engine===chromium && locale==='zh-TW') await page.screenshot({path:process.env.LIST_SCREENSHOT,fullPage:true});
  await page.selectOption('#filter','unmatched');
  assert.deepEqual(await keys(),['101','102','101']);
  const jump=page.locator('tbody tr').first().locator('button.line');
  assert.equal(await jump.innerText(),'3');
  await jump.click();
  assert.equal(await page.locator('textarea').first().evaluate(el=>el.value.slice(el.selectionStart,el.selectionEnd)),'101\tAB');
  await page.click('#copy');
  assert.match(await page.evaluate(()=>window.exported),/101\tAB\t2\t1\t3\t\n/);
  await page.click('#copyA');
  assert.equal(await page.evaluate(()=>window.exported),"101\tAB\n102\t'=Q");
  await page.click('#copyB');
  assert.equal(await page.evaluate(()=>window.exported),'CD\t101');
  if(process.env.LIST_UNMATCHED && engine===chromium && locale==='zh-TW') await page.screenshot({path:process.env.LIST_UNMATCHED,fullPage:true});
  for(const [index,key] of [[8,'10'],[9,'101']]){
    await page.selectOption('#filter',{index});
    assert.deepEqual(await keys(),[key]);
  }
  await page.selectOption('#filter',{index:0});
  await page.click('#swap');
  assert.deepEqual(await page.locator('tbody tr').first().locator('th,td').allTextContents(),['101','ab','1','2','1','2,3']);
  assert(await page.isHidden('#sourceActions'));
  await page.click('#reset');
  await page.locator('textarea').first().fill(Array.from({length:70},(_,i)=>'X\t'+i).join('\n'));
  await page.locator('textarea').last().fill('X');
  await page.selectOption('#filter','unmatched');
  await page.waitForFunction(()=>document.querySelector('#copyA').textContent.endsWith('(69)'));
  assert(await page.isDisabled('#copyB'));
  await page.click('#copyA');
  assert.equal(await page.evaluate(()=>window.exported.split('\n').length),69);
  await page.setViewportSize({width:350,height:540});
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await page.locator('section input[type=text]').first().fill('1,1');
  await page.waitForFunction(()=>!document.querySelector('tbody tr') && document.querySelector('#copy').disabled);
  assert.deepEqual(errors,[]);
  await page.close();
 }}finally{await b.close();}
 console.log(engine.name(),'清單核對與四語介面通過');
}})().catch(e=>{console.error(e);process.exitCode=1});
