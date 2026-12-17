"use strict";
// 以實際工作表引擎測試篩選與跨頁定位。第一個參數為執行檔，第二個為引擎可寫的暫存目錄。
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
  const file=process.argv[3]+"/filter-"+randomUUID()+".xlsx";
  const edits=[];
  for(let row=1;row<=61;row++){
    const data=row===1?["區域","產品","狀態","銷售量","營收"]: [
      row%2?"北區":"南區",["螢幕","鍵盤","滑鼠"][row%3],row%4?"已出貨":"待出貨",String(row),"=D"+row+"*500"];
    data.forEach((input,i)=>edits.push({sheet:0,row,column:i+1,input}));
  }
  assert(cli("save",["-",file],{edits}).saved);
  const browser=await engine.launch(engine===webkit && process.env.WEBKIT_BIN ? {executablePath:process.env.WEBKIT_BIN} : {});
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
    await page.click("#view-tab");
    await page.click("#range-filter");
    const rows=page.locator("#filter-scroll tbody tr");
    await page.waitForSelector("#filter-col-1");
    assert.equal(await rows.count(),28);
    await page.click("#filter-col-2");
    await page.locator("#filter-values label").filter({hasText:"鍵盤"}).click();
    await page.check("#filter-exclude");
    await page.fill("#filter-search","滑鼠");
    await page.waitForFunction(()=>document.querySelectorAll("#filter-values label").length===1);
    await page.click("#filter-apply");
    await page.waitForFunction(()=>document.querySelector("#filter-count").textContent.includes("/ 40 "));
    assert(!(await page.textContent("#filter-scroll tbody")).includes("鍵盤"));
    await page.click("#filter-col-2");
    assert(await page.isChecked("#filter-exclude"));
    assert(await page.locator("#filter-values label").filter({hasText:"鍵盤"}).locator("input").isChecked());
    if(process.env.OFFICE_SCREENSHOTS) await page.screenshot({path:process.env.OFFICE_SCREENSHOTS+"/exclude-"+engine.name()+".png"});
    await page.click("#filter-all");
    await page.waitForFunction(()=>document.querySelector("#filter-reset").disabled);
    await page.click("#filter-col-4");
    assert(!await page.isChecked("#filter-exclude"));
    await page.click("#filter-duplicate");
    await page.waitForFunction(()=>!document.querySelectorAll("#filter-scroll tbody tr").length);
    await page.click("#filter-col-4");
    assert.equal(await page.getAttribute("#filter-duplicate","aria-pressed"),"true");
    await page.click("#filter-unique");
    await page.waitForFunction(()=>document.querySelectorAll("#filter-scroll tbody tr").length===28);
    await page.click("#filter-reset");
    await page.waitForFunction(()=>document.querySelector("#filter-reset").disabled);
    await page.click("#filter-col-1");
    await page.locator("#filter-values label").filter({hasText:"北區"}).click();
    await page.click("#filter-apply");
    await page.waitForFunction(()=>document.querySelector("#filter-count").textContent.includes("/ 30 "));
    const sort=async (col,action,first)=>{
      await page.click("#filter-col-"+col);
      await page.click("#filter-"+action+":enabled");
      await page.waitForFunction(n=>document.querySelector("#filter-scroll tbody th").textContent===String(n),first);
    };
    await sort(5,"desc",61);
    await page.click("#filter-next");
    await page.waitForFunction(()=>document.querySelectorAll("#filter-scroll tbody tr").length===2);
    assert.equal(await rows.last().locator("th").textContent(),"3");
    await page.click("#filter-unsort");
    await page.waitForFunction(()=>document.querySelectorAll("#filter-scroll tbody tr").length===28);
    await page.click("#filter-next");
    await page.waitForFunction(()=>document.querySelectorAll("#filter-scroll tbody tr").length===2);
    assert.equal(await rows.last().locator("th").textContent(),"61");
    await page.click("#filter-col-2");
    await page.fill("#filter-search","鍵");
    await page.waitForFunction(()=>document.querySelectorAll("#filter-values label").length===1);
    await page.click("#filter-values input");
    await page.click("#filter-apply");
    await page.waitForFunction(()=>document.querySelectorAll("#filter-scroll tbody tr").length===10);
    await page.click("#filter-col-1");
    await page.waitForSelector("#filter-values input");
    const anchor=await page.locator("#filter-col-1").boundingBox();
    const menu=await page.locator("#filter-menu").boundingBox();
    assert(Math.abs(anchor.x-menu.x)<3 && menu.y>anchor.y && menu.y<anchor.y+anchor.height+8);
    if(process.env.OFFICE_SCREENSHOTS) await page.screenshot({path:process.env.OFFICE_SCREENSHOTS+"/filter-"+engine.name()+".png"});
    await page.setViewportSize({width:375,height:650});
    await page.waitForFunction(()=>{
      const r=document.querySelector("#filter-menu").getBoundingClientRect();
      return r.left>=0 && r.right<=innerWidth && r.top>=0 && r.bottom<=innerHeight;
    });
    await page.click("#filter-all");
    await page.setViewportSize({width:960,height:610});
    await page.waitForFunction(()=>document.querySelectorAll("#filter-scroll tbody tr").length===20);
    await sort(1,"asc",7);
    await sort(5,"desc",61);
    assert((await page.textContent("#filter-col-1")).includes("↑1"));
    assert((await page.textContent("#filter-col-5")).includes("↓2"));
    if(process.env.OFFICE_SCREENSHOTS) await page.screenshot({path:process.env.OFFICE_SCREENSHOTS+"/sort-"+engine.name()+".png"});
    await sort(5,"asc",7);
    await sort(1,"remove-order",4);
    await page.click("#filter-unsort");
    await page.waitForSelector("#filter-unsort:disabled",{state:"attached"});
    await page.click("#filter-reset");
    await page.waitForFunction(()=>document.querySelectorAll("#filter-scroll tbody tr").length===28);
    await page.click("#filter-next");
    await page.waitForFunction(()=>document.querySelector("#filter-scroll tbody th").textContent==="30");
    await rows.first().locator("td button").nth(1).click();
    await page.waitForFunction(()=>document.querySelector("#address").value==="B30");
    assert.equal(await page.inputValue("#input"),"螢幕");
    assert.deepEqual(errors,[]);
    console.log(engine.name(),"欄位篩選、候選搜尋、跨頁及原始位置跳轉通過");
  }finally{await browser.close();}
}
(async()=>{for(const engine of [chromium,webkit]) await run(engine);})().catch(e=>{console.error(e);process.exitCode=1;});
