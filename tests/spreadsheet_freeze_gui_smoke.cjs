"use strict";
// 以實際工作表引擎測試凍結區、跨頁定位及儲存。第一個參數為執行檔，第二個為引擎可寫的暫存目錄。
const {chromium,webkit}=require("playwright");
const {execFileSync}=require("node:child_process");
const {randomUUID}=require("node:crypto");
const assert=require("node:assert/strict");
const read=file=>require("node:fs").readFileSync(file,"utf8");
const apps=JSON.parse(execFileSync(process.argv[2],["--bundled-apps-json"],{encoding:"utf8",maxBuffer:16*1024*1024}));
const pkg=JSON.parse(apps.find(app=>app.id==="office.spreadsheet").package).view;
const cli=(cmd,paths,body={})=>JSON.parse(execFileSync(process.argv[2],["--spreadsheet-ui",cmd,...paths,"--stdin"],
  {encoding:"utf8",input:JSON.stringify(body),timeout:30000,maxBuffer:6*1024*1024}));
async function run(engine){
  const file=process.argv[3]+"/freeze-"+randomUUID()+".xlsx";
  const edits=[];
  for(let row=1;row<=48;row++) for(let column=1;column<=22;column++){
    const input=row===1?(column===1?"產品":"第 "+(column-1)+" 週"):column===1?"品項 "+String(row-1).padStart(2,"0"):String(row*column);
    edits.push({sheet:0,row,column,input});
  }
  assert(cli("save",["-",file],{edits}).saved);
  const browser=await engine.launch();
  try {
    const errors=[],page=await browser.newPage({viewport:{width:960,height:610},locale:"zh-TW"});
    page.setDefaultTimeout(12000);
    page.on("pageerror",e=>{errors.push(e.message);console.error(e.message);});
    await page.exposeFunction("sheetHost",raw=>{
      const [action,json]=raw.split("\n");
      assert(["sheet-new","sheet-page","sheet-update"].includes(action),action);
      const reply=cli(action==="sheet-update"?"update":"read",[file],JSON.parse(json||"{}"));
      assert(!reply.error,reply.error);
      return JSON.stringify(reply);
    });
    await page.setContent(pkg.html
      .replace("/* AGENTIC_OFFICE_CHROME */",read("apps/office-suite/ribbon.css"))
      .replace("<!-- AGENTIC_OFFICE_FIND -->",read("apps/office-suite/find.html")));
    await page.addStyleTag({content:read("linux/webview/controls.css")});
    await page.evaluate(()=>window.webkit={messageHandlers:{documentEditor:{postMessage:raw=>window.sheetHost(raw)}}});
    await page.addScriptTag({content:pkg.script});
    await page.addScriptTag({content:read("linux/webview/controls.js")});
    const ready=()=>page.waitForSelector("#freeze-panes:enabled",{state:"attached"});
    const cell=(r,c)=>page.locator('td[data-row="'+r+'"][data-column="'+c+'"]');
    const settle=()=>page.evaluate(()=>new Promise(done=>requestAnimationFrame(()=>requestAnimationFrame(()=>done()))));
    const scroll=async()=>{
      await page.evaluate(()=>document.querySelector("#scroller").scrollTo(360,230));
      await settle();
    };
    await ready();
    await cell(1,1).click();
    await page.click("#view-tab");
    await page.selectOption("#freeze-panes","active");
    await ready();
    const original=await cell(0,0).boundingBox();
    await scroll();
    const pinned=await cell(0,0).boundingBox();
    assert(Math.abs(pinned.x-original.x)<2 && Math.abs(pinned.y-original.y)<2,JSON.stringify({original,pinned}));
    assert(await page.evaluate(()=>document.querySelector("#scroller").scrollLeft>200 && document.querySelector("#scroller").scrollTop>150));
    assert.equal(await page.inputValue("#address"),"B2");
    await page.locator("#zoom-slider").focus();
    await page.keyboard.press("ArrowRight");
    await settle();
    const zoomed=await cell(0,0).boundingBox();
    await page.evaluate(()=>document.querySelector("#scroller").scrollBy(160,120));
    await settle();
    const zoomScroll=await cell(0,0).boundingBox();
    assert(Math.abs(zoomed.x-zoomScroll.x)<2 && Math.abs(zoomed.y-zoomScroll.y)<2);
    await page.click("#zoom-reset");
    await page.click("#undo");
    await ready();
    assert(!await cell(0,0).evaluate(c=>c.classList.contains("pane-pin")));
    await page.click("#redo");
    await ready();
    await page.click("#down");await ready();
    await page.click("#right");await ready();
    const corner=page.locator('[data-source-row="1"][data-source-column="1"]');
    assert.equal(await corner.textContent(),"產品");
    assert.equal(await page.textContent('td[data-source-row="1"][data-source-column="13"]'),"第 12 週");
    assert.equal(await page.textContent('td[data-source-row="29"][data-source-column="1"]'),"品項 28");
    await scroll();
    if(process.env.OFFICE_SCREENSHOTS) await page.screenshot({path:process.env.OFFICE_SCREENSHOTS+"/freeze-"+engine.name()+".png"});
    const pos=await corner.boundingBox();
    assert(Math.abs(pos.x-original.x)<2 && Math.abs(pos.y-original.y)<2);
    await cell(10,5).click();
    assert.equal(await page.inputValue("#address"),"R39");
    await page.fill("#input","610");
    await page.press("#input","Enter");await ready();
    assert.equal(await cell(10,5).textContent(),"610");
    await corner.click();await ready();
    await page.waitForFunction(()=>document.querySelector("#address").value==="A1");
    await page.click("#quick-save");await ready();
    const saved=cli("read",[file],{row:39,column:18});
    assert.equal(saved.cells[0][0].input,"610");
    assert.equal(saved.frozen.rows,1);
    assert.equal(saved.frozen.columns,1);
    await page.selectOption("#freeze-panes","clear");await ready();
    assert(!await cell(0,0).evaluate(c=>c.classList.contains("pane-pin")));
    await page.selectOption("#freeze-panes","row");await ready();
    assert(await cell(0,1).evaluate(c=>c.classList.contains("pane-pin")));
    assert(!await cell(1,0).evaluate(c=>c.classList.contains("pane-pin")));
    await page.selectOption("#freeze-panes","column");await ready();
    assert(!await cell(0,1).evaluate(c=>c.classList.contains("pane-pin")));
    assert(await cell(1,0).evaluate(c=>c.classList.contains("pane-pin")));
    assert.deepEqual(errors,[]);
    console.log(engine.name(),"雙向捲動、跨頁標題、欄列定位與編輯、復原、重做、儲存和取消凍結通過");
  }finally{await browser.close();}
}
(async()=>{for(const engine of [chromium,webkit]) await run(engine);})().catch(e=>{console.error(e);process.exitCode=1;});
