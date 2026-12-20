// 以封裝後的介面和實際待辦服務驗證操作，只模擬 WebView 訊息和剪貼簿。
"use strict";
const assert=require("node:assert/strict");
const {execFileSync}=require("node:child_process");
const fs=require("node:fs"),os=require("node:os"),path=require("node:path");
const engines=require("playwright-core");
const binary=process.argv[2]||"target/debug/agenticos";
const apps=JSON.parse(execFileSync(binary,["--bundled-apps-json"],{maxBuffer:64*1024*1024}));
const app=JSON.parse(apps.find(a=>a.id==="office.tasks").package);
const digest=require("node:crypto").createHash("sha256").update(JSON.stringify(app.view)).digest("hex");
const upgrades=fs.readFileSync("apps/bundled-view-updates.tsv","utf8").split("\n").filter(line=>line.startsWith("office.tasks\t"));
assert.ok(upgrades.length&&upgrades.every(line=>line.endsWith("\t"+digest)));
async function check(browser,locale,width){
 const root=fs.mkdtempSync(path.join(os.tmpdir(),"aos-tasks-"));
 const env={...process.env,HOME:root,XDG_DATA_HOME:root};
 const cli=fields=>JSON.parse(execFileSync(binary,["--tasks-ui"],{env,input:JSON.stringify(fields)}));
 const page=await browser.newPage({locale,viewport:{width,height:650}});
 try{
  const commands=[],errors=[];
  page.setDefaultTimeout(5000);
  page.on("pageerror",e=>errors.push(e.message));
  await page.route("**/*",route=>route.fulfill(route.request().url().endsWith("app.js")?
   {body:app.view.script,contentType:"application/javascript; charset=utf-8"}:
   {body:app.view.html,contentType:"text/html; charset=utf-8",
   headers:{"Content-Security-Policy":"default-src 'none';style-src 'unsafe-inline';script-src 'self'"}}));
  await page.exposeFunction("exchange",msg=>{
    if(msg.startsWith("{"))return JSON.stringify(cli(JSON.parse(msg)));
    commands.push(msg);return "OK";
  });
  await page.addInitScript(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage:window.exchange}}}}));
  const wait=()=>page.waitForSelector("main:not([aria-busy])");
  const click=async sel=>{await page.click(sel);await wait()};
  const layout=async()=>assert.deepEqual(await page.evaluate(()=>["html","main","section","aside","dialog[open]"].filter(sel=>{
    const el=document.querySelector(sel);return el&&el.scrollWidth>el.clientWidth+1;
  })),[]);
  await page.goto("https://tasks.test/");
  await wait();assert.equal(await page.title(),app.name[locale]);
  await page.waitForSelector("#empty:visible");await layout();
  await click('[data-view="today"]');await click("#add");
  assert.equal(await page.inputValue("#due"),cli({op:"task_query"}).today);
  await page.fill("#titles","週報\n買牛奶\n檢查 <b>程式</b>");await page.fill("#group","工作");
  await page.fill("#note","第一行\n第二行");await layout();
  await page.evaluate(()=>window.dispatchEvent(new Event("agenticos-editor-close")));
  await page.waitForFunction(()=>document.querySelector("dialog").open);
  await click("#save");
  assert.equal(commands[0],"stay");
  assert.equal(await page.locator("li").count(),3);
  assert.equal(await page.locator("li .detail b").count(),3);
  await click("li:first-child .star");
  await click("#copy");assert.match(commands.at(-1),/^clip\n\[ \] ★ 週報/);
  if(process.env.TASKS_SHOTS&&locale==="zh-TW")await page.screenshot({path:path.join(process.env.TASKS_SHOTS,"tasks.png")});
  await click('[data-view="important"]');
  assert.equal(await page.locator("li").count(),1);
  await click("li input");assert.equal(cli({op:"task_query",view:"done"}).total,1);
  await click('[data-view="done"]');await click("li input");
  await click('[data-view="open"]');await click("li:first-child .detail");
  await page.fill("#titles","季度報告");
  const old=cli({op:"task_query"});
  cli({op:"task_create",revision:old.revision,tasks:[{title:"外部新增"}]});
  await click("#save");assert.ok(await page.isVisible("#editor"));
  assert.equal(await page.inputValue("#titles"),"季度報告");
  assert.ok(await page.innerText("#error"));
  await click("#cancel");await click("#refresh");
  await click("li:first-child .detail");await page.fill("#titles","季度報告");await click("#clearDue");await click("#save");
  assert.equal(cli({op:"task_query",text:"季度"}).tasks[0].due,"");
  await page.fill("#filter","季度");await page.waitForSelector("li:only-child");
  await click("li .detail");await click("#remove");await click("#back");
  await click("#remove");await click("#delete");
  assert.equal(cli({op:"task_query",text:"季度"}).total,0);
  await click("#add");
  await page.fill("#titles",Array.from({length:10},(_,i)=>"事項 "+i).join("\n"));
  await click("#save");
  await click("#next");assert.equal(await page.locator("li").count(),4);
  await click("#prev");assert.equal(await page.locator("li").count(),8);
  await layout();
  const boxes=page.locator("#items input");
  const revision=cli({op:"task_query"}).revision;
  await click("#select");await page.keyboard.press("Space");
  assert.equal(await page.locator("#items .picked").count(),8);
  await click("#items li:first-child label");
  assert.equal(await page.locator("#selectPage").evaluate(el=>el.indeterminate),true);
  assert.equal(await page.isDisabled("#scope"),true);
  await click("#next");await click("#items li:last-child label");
  await click("#prev");assert.equal(await page.locator("#items .picked").count(),7);
  assert.equal(await boxes.first().isChecked(),false);
  await click("#editBatch");await layout();
  assert.equal(await page.locator("#review li").count(),8);
  assert.equal(await page.isDisabled("#saveBatch"),true);
  await page.keyboard.press("Escape");await page.waitForSelector("#batch",{state:"hidden"});
  assert.equal(cli({op:"task_query"}).revision,revision);
  await click("#editBatch");
  await page.selectOption("#completion","yes");await page.selectOption("#priority","yes");
  await page.selectOption("#dateMode","set");await page.fill("#batchDate","2032-02-29");
  await page.selectOption("#listMode","set");await page.fill("#batchList","交接");
  await layout();
  assert.ok(await page.locator("#saveBatch").evaluate(el=>el.getBoundingClientRect().bottom<=innerHeight));
  if(process.env.TASKS_SHOTS)await page.screenshot({path:path.join(process.env.TASKS_SHOTS,"tasks-"+locale+".png")});
  await click("#saveBatch");
  const bulk=cli({op:"task_query",view:"done",list:"交接"});
  assert.equal(bulk.total,8);assert.ok(bulk.tasks.every(item=>item.due==="2032-02-29"&&item.important));
  assert.equal(await page.locator("#scope option:checked").innerText(),"工作");
  await page.selectOption("#scope","0");await wait();
  await click('[data-view="done"]');await click("#select");await click("#selectPage");await click("#editBatch");
  await page.selectOption("#completion","no");await page.selectOption("#dateMode","clear");
  await page.selectOption("#listMode","set");await page.fill("#batchList","工作");
  await click("#saveBatch");await click('[data-view="open"]');
  const after=cli({op:"task_query",view:"important",list:"工作"});
  assert.equal(after.total,8);assert.ok(after.tasks.every(item=>!item.due));
  await click("#select");await click("#selectPage");await click("#next");await click("#selectPage");
  cli({op:"task_create",revision:after.revision,tasks:[{title:"外部變更",list:"工作"}]});
  await click("#prev");
  assert.equal(await page.isVisible("#batchBar"),false);
  assert.ok(await page.isVisible("#status.alert"));
  await click("#select");await click("#selectPage");await click("#editBatch");
  await page.selectOption("#completion","yes");
  const current=cli({op:"task_query"});
  cli({op:"task_create",revision:current.revision,tasks:[{title:"再變更",list:"工作"}]});
  await click("#saveBatch");
  assert.ok(await page.isVisible("#status.alert"));assert.equal(cli({op:"task_query",view:"done"}).total,0);
  await layout();
  await page.selectOption("#scope","1");await wait();assert.equal(await page.locator("#items li").count(),1);
  const extra=cli({op:"task_create",revision:cli({op:"task_query"}).revision,
    tasks:Array.from({length:24},(_,i)=>({title:"排程 "+i}))});
  await click("#refresh");await click("#select");
  for(let n=0;n<3;n++){
    await page.keyboard.press("Control+a");
    assert.ok(await page.locator("#selectPage").isChecked());
    await click("#next");
  }
  await click("#items label");
  assert.equal(await page.locator("#items .picked").count(),0);
  assert.ok(await page.isVisible("#status.alert"));
  await click("#editBatch");assert.equal(await page.locator("#review li").count(),24);
  await click("#backBatch");await page.keyboard.press("Escape");
  assert.equal(await page.isVisible("#batchBar"),false);
  assert.equal(cli({op:"task_query"}).revision,extra.revision);
  await click('[data-view="recurring"]');
  await click("#add");
  assert.equal(await page.inputValue("#repeat"),"weekly");
  assert.ok(await page.isVisible("#repeatHelp"));
  await page.fill("#titles","例行盤點");
  await page.fill("#group","倉庫");
  await page.selectOption("#repeat","monthly");await click("#clearDue");await click("#save");
  assert.equal(await page.evaluate(()=>document.activeElement.id),"due");
  assert.equal(cli({op:"task_query"}).revision,extra.revision);
  await page.fill("#due","2096-01-31");
  assert.ok(await page.locator("#due").evaluate(el=>el.clientWidth>=148));
  if(locale==="zh-TW"){
   await page.setViewportSize({width:796,height:509});
   await layout();
   const pos=await page.evaluate(()=>{
    const box=id=>document.getElementById(id).getBoundingClientRect();
    return [box("note").bottom,box("actions").top,box("actions").bottom,innerHeight];
   });
   assert.ok(pos[0]<=pos[1]&&pos[2]<=pos[3],pos.join());
   await page.setViewportSize({width,height:650});
  }
  await layout();
  if(process.env.TASKS_SHOTS)await page.screenshot({path:path.join(process.env.TASKS_SHOTS,"repeat-edit-"+locale+".png")});
  await click("#save");await click('[data-view="recurring"]');
  assert.equal(await boxes.count(),1);
  assert.match(await page.innerText("li .detail"),/↻/);
  await click("#copy");assert.match(commands.at(-1),/2096-01-31 · ↻/);
  for(const date of ["2096-02-29","2096-03-31"]){
   await click("#items input");
   assert.ok((await page.innerText("#status")).includes(date));
   assert.equal(await boxes.count(),1);
   assert.ok((await page.innerText("#items")).includes(date));
   await click(".detail");assert.equal(await page.inputValue("#repeat"),"monthly");await click("#save");
  }
  await click('[data-view="all"]');
  assert.equal(await boxes.count(),3);
  assert.equal(await page.locator("#items li.finished").count(),2);
  await layout();
  if(process.env.TASKS_SHOTS)await page.screenshot({path:path.join(process.env.TASKS_SHOTS,"repeat-list-"+locale+".png")});
  await click("#items .finished .detail");assert.ok(await page.isHidden("#repeat"));await click("#cancel");
  await click('[data-view="recurring"]');await click("#select");await click("#selectPage");await click("#editBatch");
  await page.selectOption("#dateMode","clear");await click("#saveBatch");
  assert.ok(await page.innerText("#batchError"));
  await page.selectOption("#batchRepeat","none");await click("#saveBatch");
  assert.equal(cli({op:"task_query",view:"recurring"}).total,0);
  await click('[data-view="open"]');await click("#select");await click("#selectPage");await click("#editBatch");
  await page.selectOption("#dateMode","set");await page.fill("#batchDate","2096-03-31");
  await page.selectOption("#batchRepeat","weekly");await page.selectOption("#completion","yes");
  await layout();await click("#saveBatch");
  assert.equal(cli({op:"task_query",view:"recurring"}).tasks[0].due,"2096-04-07");
  await page.evaluate(()=>window.dispatchEvent(new Event("agenticos-editor-close")));
  await page.waitForFunction(()=>!document.querySelector("dialog").open);
  assert.equal(commands.at(-1),"close");assert.deepEqual(errors,[]);
 }finally{await page.close();fs.rmSync(root,{recursive:true,force:true});}
}
(async()=>{
 for(const engine of ["chromium","webkit"]){
  const browser=await engines[engine].launch({executablePath:process.env[engine.toUpperCase()+"_PATH"]});
  try{
   for(const [locale,width] of [["zh-TW",840],["en",360],["ja",620],["ko",340]])await check(browser,locale,width);
  }finally{await browser.close();}
  console.log(engine+" 待辦四語系、窄視窗、日期必填、月末、重複清單、跨頁選取、批次修改、取消及並行衝突通過");
 }
})().catch(e=>{console.error(e);process.exitCode=1});
