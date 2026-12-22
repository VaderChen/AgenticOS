"use strict";
// 使用桌面實際封裝及 XLSX 服務。測試只接管 WebView 通訊，檔案建立在指定的暫存目錄。
const pw=require("playwright-core"),fs=require("node:fs"),cp=require("node:child_process");
const assert=require("node:assert/strict"),{randomUUID}=require("node:crypto");
const [bin,dir]=process.argv.slice(2);
const distinct=require("./spreadsheet_distinct_gui_smoke.cjs");
const options={encoding:"utf8",timeout:30000,maxBuffer:64<<20};
const cli=(action,files,input="{}")=>JSON.parse(cp.execFileSync(bin,["--spreadsheet-ui",action,...files,"--stdin"],{...options,input}));
const apps=JSON.parse(cp.execFileSync(bin,["--bundled-apps-json"],options));
const {view}=JSON.parse(apps.find(a=>a.id==="office.spreadsheet").package);
const pause=ms=>new Promise(done=>setTimeout(done,ms));
async function run(engine,browser,locale){
  const file=dir+"/split-"+randomUUID()+".xlsx";
  const edits=[["訂單明細","編號","品項","店別","檢核"],['\'001,"鉛筆, 2B",北店',"原值","","","=LEN(B2)"],
    ["'002,  文件夾  ,南店"],["'003,=1+2","","","原值"],["'004，，　紙張　，東店"],["'最後,一筆"]]
    .flatMap((line,r)=>line.map((input,c)=>({input,sheet:0,row:r+1,column:c+1})));
  edits.push(...distinct.fixture());
  assert(cli("save",["-",file],JSON.stringify({edits})).saved);
  const original=fs.readFileSync(file);
  const page=await browser.newPage({viewport:{width:1056,height:478},locale});
  page.setDefaultTimeout(11000);
  let delay=0,previews=0,saves=0;
  const errors=[];
  page.on("pageerror",e=>{errors.push(e.message);console.error(e);});
  const cell=(r,c)=>page.locator('td[data-row="'+(r-1)+'"][data-column="'+(c-1)+'"]');
  const ready=()=>page.waitForSelector("#split-text:enabled",{state:"attached"});
  const enable=()=>page.waitForSelector("#split-dialog[open] #split-apply:enabled");
  async function select(){
    await cell(2,1).click();
    await cell(4,1).click({modifiers:["Shift"]});
    assert.equal(await page.inputValue("#address"),"A2:A4");
  }
  const shot=async name=>{if(locale==="zh-TW") await page.screenshot({path:dir+"/"+engine+"-split-"+name+".png"});};
  try{
    await page.exposeFunction("sheetHost",async raw=>{
      const [action,input]=raw.split("\n");
      assert(["sheet-page","sheet-new","sheet-update"].includes(action),action);
      if(action==="sheet-update")saves++;
      if(input && (JSON.parse(input).split_text || JSON.parse(input).distinct_rows)){
        previews++;
        if(delay){const ms=delay;delay=0;await pause(ms);}
      }
      return JSON.stringify(cli(action==="sheet-update"?"update":"read",[file],input));
    });
    await page.setContent(view.html);
    await page.addStyleTag({path:"linux/webview/controls.css"});
    await page.evaluate(()=>window.webkit={messageHandlers:{documentEditor:{postMessage:window.sheetHost}}});
    await page.addScriptTag({content:view.script});
    await page.addScriptTag({path:"linux/webview/controls.js"});
    await ready();
    await page.click("#home-tab");
    await distinct.check({page,locale,ready,enable,cell,shot});
    assert.equal(saves,0);
    assert.deepEqual(fs.readFileSync(file),original);
    await select();
    await page.click("#split-text");
    await page.waitForSelector("#split-warning:visible");
    assert.equal(await page.evaluate(()=>document.activeElement.id),"split-separator");
    assert.equal(await page.inputValue("#split-destination"),"B2");
    assert.equal(await page.locator("#split-rows td[data-replace]").count(),2);
    assert.equal(await page.locator("#split-rows td").nth(1).textContent(),"鉛筆, 2B");
    assert(await page.isDisabled("#split-apply"));
    assert.equal(await page.locator("#split-rows td[data-replace] del").first().textContent(),"原值");
    assert.equal(await page.locator("#split-rows td[data-replace] span").first().textContent(),"001");
    assert((await page.locator("#split-rows td[data-replace] span").last().textContent()).length>0);
    await shot("conflict");
    await page.check("#split-overwrite");
    await enable();
    await page.check("#split-trim");
    await page.waitForSelector("#split-warning:visible");
    assert(!await page.isChecked("#split-overwrite"));
    assert(await page.isDisabled("#split-apply"));
    assert.equal(await page.locator("#split-rows td").nth(4).textContent(),"文件夾");
    await page.keyboard.press("Escape");
    await page.waitForSelector("#split-dialog",{state:"hidden"});
    assert.equal(await cell(2,2).textContent(),"原值");
    assert.deepEqual(fs.readFileSync(file),original);
    await cell(5,1).click();
    await page.click("#split-text");
    await page.selectOption("#split-separator","");
    await page.fill("#split-other","，");
    await page.check("#split-merge");
    await page.check("#split-trim");
    await enable();
    assert.deepEqual(await page.locator("#split-rows td").allTextContents(),["004","紙張","東店"]);
    await page.setViewportSize({width:344,height:440});
    assert(await page.evaluate(()=>{const d=document.querySelector("#split-dialog");
      return d.scrollWidth<=d.clientWidth+1 && d.getBoundingClientRect().width<=innerWidth;}));
    await shot("narrow");
    await page.click("#split-cancel");
    await page.setViewportSize({width:1056,height:478});
    await select();
    await page.click("#split-text");
    await page.waitForSelector("#split-warning:visible");
    await page.fill("#split-destination","XFD1");
    assert(await page.isDisabled("#split-apply"));
    delay=380;
    await page.fill("#split-destination","F5");
    await pause(220);
    await page.fill("#split-destination","N30");
    await enable();
    assert((await page.innerText("#split-message")).includes("N30:P32"));
    const count=previews;
    await page.click("#split-apply");await ready();
    assert.equal(previews,count);
    // data-row 和 data-column 從畫面所在頁起算。此頁左上角是 M29。
    assert.equal(await page.inputValue("#address"),"N30");
    assert.equal(await cell(2,2).textContent(),"001");
    assert.equal(await cell(4,3).textContent(),"=1+2");
    await page.click("#undo");await ready();
    assert.equal(await cell(2,2).textContent(),"");
    await page.fill("#address","A2:A4");
    await page.press("#address","Enter");await ready();
    await page.click("#split-text");
    await page.waitForSelector("#split-warning:visible");
    await page.check("#split-overwrite");
    await page.click("#split-apply");await ready();
    assert.equal(await cell(2,2).textContent(),"001");
    assert.equal(await cell(2,5).textContent(),"3");
    assert.equal(await cell(4,4).textContent(),"");
    await page.click("#undo");await ready();
    assert.equal(await cell(2,2).textContent(),"原值");
    assert.equal(await cell(4,4).textContent(),"原值");
    await page.click("#redo");await ready();
    assert.equal(saves,0);
    await page.click("#quick-save");await ready();
    assert.equal(saves,1);
    const saved=cli("read",[file]).cells;
    assert.equal(saved[1][1].display,"001");
    assert.equal(saved[3][2].display,"=1+2");
    assert.equal(saved[3][2].formula,false);
    if(locale==="zh-TW"){
      // 從搜尋指令進入，確認 2048 格結果可捲動，按 Esc 不保留預覽列或改動文件。
      await page.fill("#address","A6:A1029");
      await page.press("#address","Enter");
      await ready();
      await page.waitForFunction(()=>document.querySelector("#address").value==="A6:A1029");
      await page.click("#office-search");
      await page.fill("#command-query","文字分欄");
      await page.press("#command-query","Enter");
      await enable();
      assert.equal(await page.locator("#split-rows td").count(),2048);
      assert.equal(await page.locator("#split-rows th").last().textContent(),"1029");
      assert(await page.locator("#split-scroll").evaluate(e=>e.scrollHeight>e.clientHeight));
      await page.locator("#split-scroll").focus();
      await page.keyboard.press("Escape");
      await page.waitForFunction(()=>!document.querySelector("#split-dialog[open],#split-rows td"));
      assert.equal(saves,1);
    }
    await distinct.save({page,ready,enable,cell,
      read:(row,column)=>cli("read",[file],JSON.stringify({sheet:0,row,column})).cells});
    assert.equal(saves,2);
    assert.deepEqual(errors,[]);
    console.log(engine,locale,"不重複清單、分欄預覽、覆寫保護、取消、自訂分隔符號、窄視窗、跨頁、過期回覆、復原重做與存檔通過");
  }catch(error){
    console.error(engine,locale,(await page.innerText("#split-dialog")).slice(0,210),await page.textContent("#file-state"));
    await page.screenshot({path:dir+"/"+engine+"-split-fail.png"});throw error;
  }finally{await page.close();fs.unlinkSync(file);}
}
(async()=>{
  for(const name of ["webkit","chromium"]){
    const browser=await pw[name].launch(name==="webkit"?{executablePath:process.env.GAMES_WEBKIT_BIN}:{});
    try{for(const locale of ["zh-TW","en-US","ja-JP","ko-KR"])await run(name,browser,locale);}
    finally{await browser.close();}
  }
})().catch(err=>{console.error(err);process.exitCode=1;});
