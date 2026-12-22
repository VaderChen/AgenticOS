"use strict";
// 使用實際封裝、XLSX、Rust 服務及暫存目錄。僅替代視窗通訊和剪貼簿。
const pw = require("playwright-core"), fs = require("node:fs"), cp = require("node:child_process");
const assert = require("node:assert/strict"), {randomUUID} = require("node:crypto");
const [bin,dir] = process.argv.slice(2);
const options = {encoding:"utf8",timeout:30000,maxBuffer:64<<20};
const cli = (action,files,input="{}") => JSON.parse(cp.execFileSync(bin,["--spreadsheet-ui",action,...files,"--stdin"],{...options,input}));
const apps = JSON.parse(cp.execFileSync(bin,["--bundled-apps-json"],options));
const {view} = JSON.parse(apps.find(a=>a.id==="office.spreadsheet").package);
const pause = ms => new Promise(done=>setTimeout(done,ms));
async function run(engine,browser,locale){
  const file=dir+"/special-"+randomUUID()+".xlsx";
  const edits=[["採購品項","單價","數量","小計","調整倍率"],["筆記本","120","4","=B2*C2","=1+0.05"],
      ["資料夾","60","10","=B3*C3"],["便利貼","40","8","=B4*C4"],["合計","","","=SUM(D2:D4)"]]
    .flatMap((line,r)=>line.map((input,c)=>({input,sheet:0,row:r+1,column:c+1})));
  assert(cli("save",["-",file],JSON.stringify({edits})).saved);
  const original=fs.readFileSync(file);
  const page=await browser.newPage({viewport:{width:1040,height:610},locale});
  page.setDefaultTimeout(9000);
  const errors=[];
  page.on("pageerror",error=>{errors.push(error.message);console.error(error);});
  let clipboard="",applied=0,previewed=0,delay=0,reads=0;
  const cell=(r,c)=>page.locator('td[data-row="'+(r-1)+'"][data-column="'+(c-1)+'"]');
  const ready=()=>page.waitForSelector("#paste-special:enabled",{state:"attached"});
  const preview=()=>page.waitForSelector("#special-dialog[open] #special-apply:enabled");
  const range=async()=>{
    await cell(2,2).click();await cell(4,2).click({modifiers:["Shift"]});
    assert.equal(await page.inputValue("#address"),"B2:B4");
  };
  const shot=async name=>{if(locale==="zh-TW") await page.screenshot({path:dir+"/"+engine+"-"+name+".png"});};
  try {
    await page.exposeFunction("sheetHost",async raw=>{
      if(raw.startsWith("sheet-grid-store\n")) {clipboard="G\n"+raw.split("\n")[1];return "OK";}
      if(raw==="sheet-grid-read"){reads++;return clipboard;}
      const [action,input]=raw.split("\n");
      assert(["sheet-page","sheet-new","sheet-update"].includes(action),action);
      if(action==="sheet-update") applied++;
      if(input && JSON.parse(input).paste){
        previewed++;
        if(delay){const ms=delay;delay=0;await pause(ms);}
      }
      return JSON.stringify(cli(action==="sheet-update"?"update":"read",[file],input));
    });
    await page.setContent(view.html);
    await page.addStyleTag({path:"linux/webview/controls.css"});
    await page.evaluate(()=>window.webkit={messageHandlers:{documentEditor:{postMessage:window.sheetHost}}});
    await page.addScriptTag({content:view.script});
    await page.addScriptTag({path:"linux/webview/controls.js"});
    await ready();await page.click("#home-tab");
    assert.equal(await cell(5,4).textContent(),"1400");
    await cell(2,5).click();await page.click("#copy");await ready();
    assert(clipboard.startsWith("G\n"));
    await range();
    await page.keyboard.press("Control+Alt+v");
    await page.waitForSelector("#special-dialog[open]");
    assert.equal(await page.evaluate(()=>document.activeElement.id),"special-operation");
    await page.selectOption("#special-operation","multiply");await preview();
    assert.equal(await page.locator("#special-list>div").count(),3);
    assert((await page.innerText("#special-list")).includes("126"));
    assert((await page.innerText("#special-list")).includes("× 1.05"));
    assert(await page.isChecked("#special-values"));
    assert(await page.isDisabled("#special-values"));
    assert.equal(await cell(2,2).textContent(),"120");
    assert.equal(reads,1);assert.equal(applied,0);
    await shot("preview");
    const count=previewed;
    clipboard="P\n999";
    await page.click("#special-apply");await ready();
    assert.equal(previewed,count);assert.equal(reads,1);
    assert.equal(await cell(5,4).textContent(),"1470");
    await page.click("#undo");await ready();
    assert.equal(await cell(5,4).textContent(),"1400");
    await page.click("#redo");await ready();
    assert.equal(await cell(5,4).textContent(),"1470");
    await range();
    clipboard="P\n0";
    await page.click("#paste-special");
    await page.selectOption("#special-operation","divide");
    await page.waitForFunction(()=>!document.querySelector("#special-message").textContent.includes("…"));
    assert(await page.isDisabled("#special-apply"));
    assert.equal(await page.locator("#special-list>div").count(),0);
    await page.keyboard.press("Escape");
    await page.waitForSelector("#special-dialog",{state:"hidden"});
    assert.equal(await cell(5,4).textContent(),"1470");
    assert(original.equals(fs.readFileSync(file)));
    await range();clipboard="P\n2\t\t4";
    await page.click("#paste-special");
    await page.check("#special-transpose");await page.check("#special-skip");
    await page.selectOption("#special-operation","subtract");await preview();
    assert.equal(await page.locator("#special-list>div").count(),2);
    assert((await page.innerText("#special-list")).includes("124"));
    for(const [width,height] of [[680,410],[344,650]]){
      await page.setViewportSize({width,height});
      assert(await page.locator("#special-dialog").evaluate(node=>node.scrollWidth<=node.clientWidth+1&&
        node.getBoundingClientRect().bottom<=innerHeight+1),locale+" 超出視窗");
    }
    await shot("narrow");
    await page.click("#special-cancel");
    await page.setViewportSize({width:1040,height:610});
    assert.equal(applied,0);
    await cell(2,4).click();clipboard="P\n5";
    await page.click("#paste-special");await page.selectOption("#special-operation","add");
    await preview();
    assert.equal(await page.isDisabled("#special-tile"),true);
    const changes=await page.locator("#special-list span").allTextContents();
    assert.deepEqual(changes,["D2","ƒ 504","＋ 5","→","509"]);
    await page.click("#special-cancel");
    assert.equal(await cell(2,4).textContent(),"504");
    if(locale==="zh-TW"){
      // 已取消的請求晚到時，不得覆蓋新一輪預覽。
      const seen=previewed;
      delay=600;clipboard="P\n5566";await page.click("#paste-special");
      for(let i=0;i<30&&previewed===seen;i++)await pause(50);
      assert.equal(previewed,seen+1);
      await page.keyboard.press("Escape");await page.waitForSelector("#special-dialog",{state:"hidden"});
      clipboard="P\n77";await page.click("#paste-special");await preview();
      assert(!(await page.innerText("#special-list")).includes("5566"));
      assert((await page.innerText("#special-list")).includes("77"));
      await page.click("#special-cancel");
    }
    await page.click("#quick-save");await ready();
    assert.equal(applied,1);
    assert.equal(cli("read",[file]).cells[4][3].display,"1470");
    assert.deepEqual(errors,[]);
    console.log(engine,locale,"複製公式值、即時預覽、重複貼上、取消、除零、轉置、略過空白、窄視窗、復原重做及存檔通過");
  }catch(error){
    console.error(engine,locale,(await page.innerText("#special-dialog")).slice(0,240),await page.textContent("#file-state"));
    await page.screenshot({path:dir+"/"+engine+"-fail.png"});throw error;
  }finally{await page.close();fs.unlinkSync(file);}
}
(async()=>{
  for(const name of ["webkit","chromium"]){
    const browser=await pw[name].launch();
    try{for(const locale of ["zh-TW","en-US","ja-JP","ko-KR"])await run(name,browser,locale);}
    finally{await browser.close();}
  }
})().catch(err=>{console.error(err);process.exitCode=1;});
