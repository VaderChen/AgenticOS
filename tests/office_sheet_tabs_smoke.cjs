"use strict";

// 用正式 CLI 讀寫暫存副本。第 3 個參數可提供另一份 XLSX 原檔。
// node tests/office_sheet_tabs_smoke.cjs /路徑/agenticos /可寫暫存目錄 [樣本.xlsx]
const assert = require("node:assert/strict");
const { execFile, execFileSync } = require("node:child_process");
const { createHash } = require("node:crypto");
const fs = require("node:fs/promises");
const path = require("node:path");
const { chromium, webkit } = require("playwright");

const [binary, workspace, fixture] = process.argv.slice(2);
assert.ok(binary && workspace, "請提供本機 CLI 及暫存目錄");
const root = path.resolve(__dirname, "..");
const load = name => fs.readFile(path.join(root,name),"utf8");
const digest = async file => createHash("sha256").update(await fs.readFile(file)).digest("hex");
const labels = {
  "zh-TW": ["新增工作表","重新命名工作表","重新命名","工作表"],
  en: ["New sheet","Rename sheet","Rename","Sheet"],
  ja: ["シートを追加","シート名を変更","変更","シート"],
  ko: ["시트 추가","시트 이름 바꾸기","이름 바꾸기","시트"]
};

function cli(action, args, body) {
  return new Promise((resolve,reject) => {
    const command = ["--spreadsheet-ui",action,...args,...(body ? ["--stdin"] : [])];
    const proc = execFile(binary,command,{timeout:90000,maxBuffer:5*1024*1024},(error,output) => {
      if (error) return reject(Error("試算表 CLI 未完成操作", {cause:error}));
      try { resolve(JSON.parse(output)); } catch { reject(Error("試算表 CLI 回應無效")); }
    });
    proc.stdin.end(body ? JSON.stringify(body) : "");
  });
}

async function test(browser, directory, locale) {
  const [addName,renameName,submitName,sheetLabel] = labels[locale];
  const source = path.join(directory,"input.xlsx"), copy = path.join(directory,"copy.xlsx");
  const large=path.join(directory,"many-names.xlsx");
  let openPath=source;
  if (fixture) {
    await fs.copyFile(fixture,source);
    await fs.chmod(source,0o600);
  } else {
    const blank=path.join(directory,"blank.xlsx");
    assert.ok((await cli("save",["-",blank],{edits:[]})).saved);
    execFileSync("python3",[path.join(__dirname,"spreadsheet_names.py"),blank,source]);
    execFileSync("python3",[path.join(__dirname,"spreadsheet_names.py"),blank,large,"257"]);
  }
  const initial = await cli("read",[source]);
  assert.ok(!initial.error,initial.error);
  const original = initial.sheet, originalName = initial.sheets[original].name, added = initial.sheets.length;
  let newName = "O'Brien 營收", expectedAdd, n = initial.sheets.length+1;
  while (initial.sheets.some(s => s.name.toLowerCase() === newName.toLowerCase())) newName += "Q";
  do { expectedAdd = sheetLabel+n++; } while (initial.sheets.some(s => s.name.toLowerCase() === expectedAdd.toLowerCase()));
  const originalHash = await digest(source);
  const page = await browser.newPage({locale,viewport:{width:375,height:690}});
  page.setDefaultTimeout(90000);
  const errors = [], writes = [], requests = [];
  let gridPacket = null;
  let current = "-", cancelSave = false, clipboard = "", rejectCopy = false;
  page.on("pageerror",error => errors.push(error.message));
  const ready = () => page.waitForFunction(() => !document.querySelector("#open").disabled);
  const activeSheet = n => page.waitForFunction(expected => document.querySelector("#sheet")?.value === String(expected) &&
    !document.querySelector("#open").disabled,n);
  const tab = i => page.locator('#sheet-tabs button[data-sheet="'+i+'"]');
  const cell = (r,c) => page.locator('td[data-row="'+r+'"][data-column="'+c+'"]');
  const last = () => requests.at(-1);
  const quoted = name => "'"+name.replaceAll("'","''")+"'";
  async function activeName(i,name) {
    await activeSheet(i);
    assert.equal(await tab(i).textContent(),name);
  }
  async function edit(r,c,text) {
    await cell(r,c).click();
    await page.fill("#input",text);
    await page.press("#input","Enter");
    await ready();
  }
  async function submit(name) {
    await page.fill("#sheet-name",name);
    await page.getByRole("button",{name:submitName,exact:true}).click();
  }
  async function invokeRename() {
    await page.click("#home-tab");
    await page.getByRole("button",{name:renameName,exact:true}).click();
    await page.waitForFunction(() => document.activeElement?.id === "sheet-name");
  }
  async function renamed(i,name) {
    await page.waitForFunction(([i,name]) => document.querySelector('#sheet-tabs button[data-sheet="'+i+'"]')?.textContent === name,
      [i,name]);
    await activeSheet(i);
  }
  async function saveCopy() {
    await page.click("#file-tab");
    await page.click("#save");
    await ready();
  }

  try {
    await page.exposeFunction("sheetHost", async raw => {
      // 模擬桌面橋接延遲，確認剪下與貼上期間不會先開放下一筆編輯。
      if (raw.startsWith("sheet-grid-")) await new Promise(resolve=>setTimeout(resolve,40));
      if (raw.startsWith("sheet-grid-store\n")) {
        if (rejectCopy) return "E";
        const packet=raw.slice(raw.indexOf("\n")+1), split=packet.indexOf("\n");
        assert.ok(split>0);
        gridPacket=packet.slice(0,split);
        clipboard=packet.slice(split+1);
        return "OK";
      }
      if (raw==="sheet-grid-read") return gridPacket ? "G\n"+gridPacket : "P\n"+clipboard;
      if (raw.startsWith("clip\n")) { if (rejectCopy) return "E"; gridPacket=null; clipboard=raw.slice(5); return "OK"; }
      if (raw === "paste") return "P\n" + clipboard;
      const at = raw.indexOf("\n"), cmd = (at < 0 ? raw : raw.slice(0,at)).replace(/^sheet-/,"");
      const body = at < 0 ? undefined : JSON.parse(raw.slice(at+1));
      let response;
      if (cmd === "new" || cmd === "open") {
        current = cmd === "new" ? "-" : openPath;
        response = await cli("read",[current]);
      } else if (cmd === "page") { requests.push(body); response = await cli("read",[current],body); }
      else if (cmd === "save" || cmd === "update") {
        if (cmd === "save" && cancelSave) { cancelSave=false; return "C"; }
        response = await cli(cmd,cmd === "save" ? [current,copy] : [current],body);
        writes.push({body,response});
        if (cmd === "save" && response.saved) current=copy;
      } else throw Error("非預期的試算表指令");
      return JSON.stringify(response);
    });
    const html = (await load("apps/spreadsheet/index.html"))
      .replace("/* AGENTIC_OFFICE_CHROME */",await load("apps/office-suite/ribbon.css"))
      .replace("<!-- AGENTIC_OFFICE_FIND -->",await load("apps/office-suite/find.html"));
    await page.setContent(html);
    await page.addStyleTag({content:await load("linux/webview/controls.css")});
    await page.evaluate(() => { window.webkit = {messageHandlers:{documentEditor:{postMessage:value=>window.sheetHost(value)}}}; });
    await page.addScriptTag({content:await load("apps/spreadsheet/sheet.bundle.js")});
    await page.addScriptTag({content:await load("linux/webview/controls.js")});
    await ready();
    if (process.env.OFFICE_TEST_WALK) {
      async function jump(area) {
        await page.fill("#address",area);
        await page.press("#address","Enter"); await ready();
        assert.equal(await page.inputValue("#address"),area);
      }
      async function step(key,r,c,area="A1:B2") {
        await page.keyboard.press(key); await ready();
        assert.equal(await page.inputValue("#address"),area,key);
        assert(await cell(r,c).evaluate(el=>el===document.activeElement),key+" "+r+","+c);
      }
      await jump("A1:B2");
      await step("Shift+Tab",1,1);
      await step("Tab",0,0);
      await step("Enter",1,0);
      await step("Enter",0,1);
      await step("Shift+Enter",1,0);
      await step("Shift+Enter",0,0);
      await page.keyboard.press("F2");
      await page.fill("#input","=6*7");
      await step("Tab",0,1);
      await page.waitForFunction(()=>document.querySelector('td[data-row="0"][data-column="0"]').textContent==="42");
      await ready();
      assert.equal(await page.inputValue("#address"),"A1:B2");
      await step("Tab",1,0);
      await step("Escape",1,0,"A2");
      await page.keyboard.press("Control+z"); await ready();
      assert.equal(await cell(0,0).textContent(),"");
      await jump("A28:B29");
      await step("Enter",0,0,"A28:B29");
      await step("Shift+Enter",27,0,"A28:B29");
      await step("Escape",27,0,"A28");
      await step("Tab",27,1,"B28");
      assert.deepEqual(errors,[]);
      assert.equal(await digest(source),originalHash);
      console.log(locale+" 選區循環、編輯重算、復原、跨頁與退出選區通過");
      return;
    }
    if (process.env.OFFICE_TEST_NAV) {
      await page.click("#open");
      await activeSheet(original);
      await cell(2,2).click();
      const press=async (key,value)=>{
        await page.keyboard.press(key);
        await ready();
        assert.equal(await page.inputValue("#address"),value,key);
        assert.equal(await page.evaluate(()=>document.activeElement.tagName),"TD");
      };
      await page.evaluate(()=>window.firstName=document.querySelector("#names option"));
      const count=requests.length;
      await press("PageDown","C31");
      await press("Shift+PageDown","C31:C59");
      await press("Shift+PageUp","C31");
      await press("PageUp","C3");
      assert.equal(requests.length,count+1);
      await press("Alt+PageDown","O3");
      await press("Alt+Shift+PageDown","O3:AA3");
      await press("Alt+PageUp","O3");
      await press("Alt+PageUp","C3");
      assert.equal(requests.length,count+2);
      assert(await page.evaluate(()=>window.firstName===document.querySelector("#names option")));
      await page.fill("#address","XFD1048576");
      await page.press("#address","Enter"); await ready();
      const far=requests.length;
      await press("PageDown","XFD1048576");
      await press("Alt+PageDown","XFD1048576");
      assert.equal(requests.length,far);
      await page.keyboard.press("Shift+F11"); await activeSheet(added);
      await cell(0,0).click();
      await page.keyboard.press("Control+PageUp"); await activeSheet(original);
      await page.keyboard.press("Control+PageDown"); await activeSheet(added);
      const reads=requests.length;
      await page.keyboard.press("Control+PageUp"); await activeSheet(original);
      await page.keyboard.press("Control+PageDown"); await activeSheet(added);
      assert.equal(requests.length,reads);
      await edit(0,0,"新草稿");
      await cell(0,0).click();
      await page.keyboard.press("Control+PageUp"); await activeSheet(original);
      await page.keyboard.press("Control+PageDown"); await activeSheet(added);
      assert.equal(await cell(0,0).textContent(),"新草稿");
      assert.deepEqual(errors,[]);
      assert.equal(await digest(source),originalHash);
      console.log("試算表八次翻頁兩次讀取，命名選單重用、跨頁擴選、切換工作表與草稿隔離通過");
      return;
    }
    if (process.env.OFFICE_TEST_TEXT) {
      await page.click("#home-tab");
      const widths = {"zh-TW":["英數轉半形","英數轉全形"],en:["Halfwidth letters and digits","Fullwidth letters and digits"],
        ja:["英数字を半角にする","英数字を全角にする"],ko:["영숫자 반각 변환","영숫자 전각 변환"]};
      for (const [i,key] of ["halfwidth","fullwidth"].entries())
        assert.equal(await page.locator("#text-transform option[value="+key+"]").textContent(),widths[locale][i]);
      await edit(0,0,"ab  Cd");
      await edit(1,0,"=1+2");
      await edit(2,0,"Straße");
      await cell(0,0).click();
      await cell(2,0).click({modifiers:["Shift"]});
      await page.selectOption("#text-transform","fullwidth"); await ready();
      assert.equal(await cell(0,0).textContent(),"ａｂ  Ｃｄ");
      assert.equal(await cell(1,0).textContent(),"3");
      assert.equal(await cell(2,0).textContent(),"Ｓｔｒａßｅ");
      await page.selectOption("#text-transform","halfwidth"); await ready();
      assert.equal(await cell(0,0).textContent(),"ab  Cd");
      await page.selectOption("#text-transform","upper"); await ready();
      assert.equal(await cell(0,0).textContent(),"AB  CD");
      assert.equal(await cell(1,0).textContent(),"3");
      assert.equal(await cell(2,0).textContent(),"STRASSE");
      assert.equal(await page.inputValue("#text-transform"),"");
      await page.keyboard.press("Control+z"); await ready();
      assert.equal(await cell(2,0).textContent(),"Straße");
      await page.keyboard.press("Control+y"); await ready();
      assert.equal(await cell(2,0).textContent(),"STRASSE");
      await page.selectOption("#text-transform","compact"); await ready();
      assert.equal(await cell(0,0).textContent(),"AB CD");
      await page.selectOption("#text-transform","proper"); await ready();
      assert.equal(await cell(0,0).textContent(),"Ab Cd");
      assert.equal(await cell(1,0).textContent(),"3");
      await page.keyboard.press("Control+z"); await ready();
      assert.equal(await cell(0,0).textContent(),"AB CD");
      await page.selectOption("#text-transform","clean"); await ready();
      assert.equal(await cell(0,0).textContent(),"AB CD");
      await edit(0,1,"'42");
      await edit(1,1,"=SUM(B1:B1)");
      assert.equal(await cell(1,1).textContent(),"0");
      await cell(0,1).click();
      await page.selectOption("#text-transform","number"); await ready();
      assert.equal(await cell(1,1).textContent(),"42");
      await page.keyboard.press("Control+z"); await ready();
      assert.equal(await cell(1,1).textContent(),"0");
      await page.keyboard.press("Control+y"); await ready();
      assert.equal(await cell(1,1).textContent(),"42");
      assert.deepEqual(errors,[]);
      console.log(locale+" 文字整理、復原及重做通過");
      return;
    }
    if (process.env.OFFICE_TEST_NEAREST) {
      await page.click("#home-tab");
      const label={"zh-TW":"就近填滿空白",en:"Fill blanks from nearest",ja:"最も近い値で空白を埋める",ko:"가장 가까운 값으로 빈 셀 채우기"}[locale];
      await edit(1,0,"北");
      await edit(3,0,"南");
      await cell(0,0).click();
      await cell(4,0).click({modifiers:["Shift"]});
      await page.locator("#fill-mode").selectOption({label});
      await page.click("#fill-down"); await ready();
      assert.equal(last().fill.nearest,true);
      assert.equal(await cell(0,0).textContent(),"北");
      assert.equal(await cell(2,0).textContent(),"北");
      assert.equal(await cell(4,0).textContent(),"南");
      await page.keyboard.press("Control+z"); await ready();
      assert.equal(await cell(2,0).textContent(),"");
      await page.keyboard.press("Control+y"); await ready();
      assert.equal(await cell(2,0).textContent(),"北");
      assert.deepEqual(errors,[]);
      console.log(locale+" 就近填滿、復原及重做通過");
      return;
    }
    if (process.env.OFFICE_TEST_TREND) {
      await page.click("#home-tab");
      const label={"zh-TW":"線性趨勢",en:"Linear trend",ja:"線形トレンド",ko:"선형 추세"}[locale];
      for (const [i,value] of ["1","5","3"].entries()) await edit(i,0,value);
      await cell(0,0).click();
      await cell(4,0).click({modifiers:["Shift"]});
      await page.locator("#fill-mode").selectOption({label});
      await page.click("#fill-down"); await ready();
      assert.equal(last().fill.trend,true);
      assert.equal(await cell(3,0).textContent(),"5");
      assert.equal(await cell(4,0).textContent(),"6");
      await page.keyboard.press("Control+z"); await ready();
      assert.equal(await cell(3,0).textContent(),"");
      await page.keyboard.press("Control+y"); await ready();
      assert.equal(await cell(4,0).textContent(),"6");
      assert.deepEqual(errors,[]);
      console.log(locale+" 線性趨勢、復原及重做通過");
      return;
    }
    if (process.env.OFFICE_TEST_INTERPOLATE) {
      await page.click("#home-tab");
      const label={"zh-TW":"線性內插",en:"Linear interpolation",ja:"線形補間",ko:"선형 보간"}[locale];
      await edit(0,0,"2");
      await edit(3,0,"-4");
      await cell(0,0).click();
      await cell(3,0).click({modifiers:["Shift"]});
      await page.locator("#fill-mode").selectOption({label});
      await page.click("#fill-down"); await ready();
      assert.equal(await cell(1,0).textContent(),"0");
      assert.equal(await cell(2,0).textContent(),"-2");
      assert.equal(await cell(3,0).textContent(),"-4");
      await page.keyboard.press("Control+z"); await ready();
      assert.equal(await cell(1,0).textContent(),"");
      assert.equal(await cell(2,0).textContent(),"");
      await page.keyboard.press("Control+y"); await ready();
      assert.equal(await cell(2,0).textContent(),"-2");
      assert.deepEqual(errors,[]);
      console.log(locale+" 線性內插、復原及重做通過");
      return;
    }
    if (process.env.OFFICE_TEST_GROWTH) {
      await page.click("#home-tab");
      const mode=page.locator("#fill-mode");
      const label={"zh-TW":"等比數列",en:"Growth series",ja:"等比数列",ko:"등비수열"}[locale];
      await edit(0,0,"2");
      await edit(1,0,"-6");
      await edit(2,0,"原值");
      await cell(0,0).click();
      await cell(3,0).click({modifiers:["Shift"]});
      await mode.selectOption({label});
      await page.click("#fill-down"); await ready();
      assert.equal(await cell(2,0).textContent(),"18");
      assert.equal(await cell(3,0).textContent(),"-54");
      await page.keyboard.press("Control+z"); await ready();
      assert.equal(await cell(2,0).textContent(),"原值");
      await page.keyboard.press("Control+y"); await ready();
      assert.equal(await cell(3,0).textContent(),"-54");
      assert.deepEqual(errors,[]);
      console.log(locale+" 等比填滿、復原及重做通過");
      return;
    }
    if (process.env.OFFICE_TEST_DATES) {
      await page.click("#home-tab");
      const mode=page.locator("#fill-mode");
      const label={"zh-TW":"每月",en:"Monthly",ja:"毎月",ko:"매월"}[locale];
      await edit(0,0,"2024-01-31");
      await edit(1,0,"原值");
      await cell(0,0).click();
      await cell(3,0).click({modifiers:["Shift"]});
      await mode.selectOption({label});
      await page.click("#fill-down"); await ready();
      assert.equal(await cell(1,0).textContent(),"2024-02-29");
      assert.equal(await cell(2,0).textContent(),"2024-03-31");
      await page.keyboard.press("Control+z"); await ready();
      assert.equal(await cell(1,0).textContent(),"原值");
      await page.keyboard.press("Control+y"); await ready();
      assert.equal(await cell(3,0).textContent(),"2024-04-30");
      for(const [unit,expected] of [["quarter","2024-10-31"],["year","2027-01-31"],
                                    ["month_start","2024-04-01"],["first_weekday","2024-04-01"],
                                    ["quarter_start","2024-10-01"],["quarter_end","2024-12-31"],
                                    ["month_end","2024-04-30"],["last_weekday","2024-04-30"]]){
        await cell(0,0).click();
        await cell(3,0).click({modifiers:["Shift"]});
        await mode.selectOption(unit);
        await page.click("#fill-down"); await ready();
        assert.equal(last().fill.date_step,unit);
        assert.equal(await cell(3,0).textContent(),expected);
        if(unit==="last_weekday"){
          assert.equal(await cell(2,0).textContent(),"2024-03-29");
          await page.keyboard.press("Control+z"); await ready();
          assert.equal(await cell(2,0).textContent(),"2024-03-31");
          await page.keyboard.press("Control+y"); await ready();
          assert.equal(await cell(2,0).textContent(),"2024-03-29");
        }
      }
      assert.deepEqual(errors,[]);
      console.log(locale+" 每月填滿、復原與重做通過");
      return;
    }
    if (process.env.OFFICE_TEST_SERIAL) {
      await page.click("#home-tab");
      const mode = page.locator("#fill-mode");
      const label = {"zh-TW":"編號遞增",en:"Serial IDs",ja:"連番",ko:"일련번호"}[locale];
      await edit(0,0,"訂單-009號");
      await edit(1,0,"原值");
      await cell(0,0).click();
      await cell(3,0).click({modifiers:["Shift"]});
      await mode.selectOption({label});
      await page.click("#fill-down"); await ready();
      for (let row=0;row<4;row++)
        assert.equal(await cell(row,0).textContent(),"訂單-"+String(9+row).padStart(3,"0")+"號");
      await page.keyboard.press("Control+z"); await ready();
      assert.equal(await cell(1,0).textContent(),"原值");
      assert.equal(await cell(3,0).textContent(),"");
      await page.keyboard.press("Control+y"); await ready();
      assert.equal(await cell(3,0).textContent(),"訂單-012號");
      assert.deepEqual(errors,[]);
      console.log(locale+" 編號遞增、復原與重做通過");
      return;
    }
    if (process.env.OFFICE_TEST_CYCLE) {
      await page.click("#home-tab");
      const mode = page.locator("#fill-mode");
      assert.equal(await mode.locator("option").count(),39);
      await edit(0,0,"10");
      await edit(1,0,"20");
      await edit(2,0,"=A1+A2");
      await cell(0,0).click();
      await cell(6,0).click({modifiers:["Shift"]});
      await mode.selectOption("3");
      await page.click("#fill-down"); await ready();
      for (const [row,value] of ["10","20","30","10","20","30","10"].entries())
        assert.equal(await cell(row,0).textContent(),value);
      await cell(5,0).click();
      assert.equal(await page.inputValue("#input"),"=A4+A5");
      await page.keyboard.press("Control+z"); await ready();
      assert.equal(await cell(3,0).textContent(),"");
      assert.equal(await cell(2,0).textContent(),"30");
      await page.keyboard.press("Control+y"); await ready();
      assert.equal(await cell(6,0).textContent(),"10");
      assert.deepEqual(errors,[]);
      console.log(locale+" 循環填滿、相對公式、復原與重做通過");
      return;
    }
    if (process.env.OFFICE_TEST_GAPS) {
      await page.click("#home-tab");
      await edit(0,0,"12");
      await edit(2,0,"0");
      await edit(4,0,"=B5+2");
      await cell(0,0).click();
      await cell(5,0).click({modifiers:["Shift"]});
      await page.hover("#fill-down");
      assert.match(await page.locator(".aos-icon-hint").textContent(),/Alt/);
      await page.click("#fill-down",{modifiers:["Alt"]}); await ready();
      assert.equal(await cell(1,0).textContent(),"12");
      assert.equal(await cell(2,0).textContent(),"0");
      assert.equal(await cell(3,0).textContent(),"0");
      await cell(5,0).click();
      assert.equal(await page.inputValue("#input"),"=B6+2");
      await page.keyboard.press("Control+z"); await ready();
      assert.equal(await cell(1,0).textContent(),"");
      assert.equal(await cell(3,0).textContent(),"");
      assert.equal(await cell(2,0).textContent(),"0");
      await page.keyboard.press("Control+y"); await ready();
      assert.equal(await cell(1,0).textContent(),"12");
      assert.equal(await cell(3,0).textContent(),"0");
      const mode = page.locator("#fill-mode");
      assert.equal(await mode.locator("option").count(),39);
      assert.equal(await mode.evaluate(el=>el.selectedIndex),0);
      await edit(0,1,"2");
      await edit(1,1,"5");
      for (const [index,expected] of [[3,"5"],[1,"11"],[0,"2"]]) {
        await cell(0,1).click();
        await cell(3,1).click({modifiers:["Shift"]});
        await mode.selectOption({index});
        await page.click("#fill-down"); await ready();
        assert.equal(await cell(3,1).textContent(),expected);
        assert.equal(await cell(1,1).textContent(),index ? "5" : "2");
      }
      assert.deepEqual(errors,[]);
      console.log(locale+" 填滿模式、公式調整與復原重做通過");
      return;
    }
    if (process.env.OFFICE_TEST_SIGNS) {
      await edit(0,0,"55");
      await edit(1,0,"=-20");
      await edit(2,0,"0");
      await cell(0,0).click();
      await cell(3,0).click({modifiers:["Shift"]});
      const bar=page.locator("#range-summary");
      await page.waitForFunction(()=>document.querySelector("#range-summary").textContent.includes("SUM <0 -20"));
      assert.deepEqual((await bar.locator("button").allTextContents()).slice(-4),
        ["COUNT >0 1","SUM >0 55","COUNT <0 1","SUM <0 -20"]);
      assert.ok(await bar.evaluate(el=>el.scrollWidth<=el.clientWidth));
      const spread=bar.locator("button").filter({hasText:/^(MAX−MIN|IQR|Q1−|Q3\+)/});
      assert.deepEqual(await spread.allTextContents(),["MAX−MIN 75","IQR 37.5","Q1−1.5×IQR -66.25","Q3+1.5×IQR 83.75"]);
      await spread.nth(1).click(); await ready();
      assert.equal(clipboard,"37.5");
      await spread.last().click({modifiers:["Shift"]}); await ready();
      assert.ok(clipboard.startsWith("=QUARTILE.INC(") && clipboard.includes("+1.5*("));
      const negative=bar.locator("button").last();
      await negative.click(); await ready();
      assert.equal(clipboard,"-20");
      await negative.click({modifiers:["Shift"]}); await ready();
      assert.match(clipboard,/^=SUMIF\('.+'!\$A\$1:\$A\$4,"<0"\)$/);
      assert.deepEqual(errors,[]);
      console.log(locale+" 正負分項、窄畫面與複製小計及公式通過");
      return;
    }
    if (!fixture) {
      openPath=large;
      await page.click("#open"); await ready();
      await page.fill("#input","=SUM()");
      await page.locator("#input").evaluate(el=>el.setSelectionRange(5,5));
      await page.press("#input","F3");
      await page.click("#formula-filter-next");
      await page.waitForFunction(()=>document.querySelector("#formula-list").length===2);
      assert.equal(await page.textContent("#formula-list option:last-child"),"TestArea_256");
      await page.click("#formula-filter-prev");
      assert.equal(await page.locator("#formula-list option").count(),256);
      await page.fill("#formula-filter","AREA_256");
      await page.waitForFunction(()=>document.querySelector("#formula-list").length===1);
      assert.ok(last().name_search && !last().edits.length);
      await page.press("#formula-filter","Enter");
      await page.waitForFunction(()=>document.querySelector("#input").value==="=SUM(TestArea_256)");
      await page.press("#input","Escape");
      await page.keyboard.press("Control+F3");
      await page.fill("#manager-filter","Area_256");
      await page.waitForFunction(()=>document.querySelector("#manager-picker").value==="TestArea_256");
      assert.ok((await page.inputValue("#manager-reference")).endsWith("!D4"));
      await page.fill("#manager-reference",quoted(originalName)+"!E5");
      await page.click("#manager-ok"); await ready();
      await page.keyboard.press("Control+F3");
      await page.fill("#manager-filter","256");
      await page.waitForFunction(()=>document.querySelector("#manager-reference").value.endsWith("!E5"));
      assert.equal(last().sheet_ops[0].name,"TestArea_256");
      await page.click("#manager-cancel");
      await page.keyboard.press("Control+z"); await ready();
      assert.ok(await page.isDisabled("#undo"));
      openPath=source;
    }
    await page.click("#open");
    await activeSheet(original);
    if (!fixture) {
      const picker=page.locator("#names");
      assert.equal(await picker.getAttribute("aria-label"),{"zh-TW":"命名範圍",en:"Named ranges",ja:"名前付き範囲",ko:"이름이 지정된 범위"}[locale]);
      assert.ok(await picker.isVisible());
      assert.ok(await picker.evaluate(el=>el.getBoundingClientRect().right<=innerWidth));
      await picker.selectOption("AosSales");
      await ready();
      assert.equal(await page.inputValue("#address"),"M29:N31");
      assert.equal(await page.locator("td[aria-selected=true]").count(),6);
      const manager=page.locator("#name-manager");
      async function enterName(text) {
        await page.fill("#address",text);
        await page.press("#address","Enter");
        await ready();
      }
      await enterName("aossales");
      assert.ok(!await manager.isVisible());
      assert.equal(await page.inputValue("#address"),"M29:N31");
      await enterName("  季度合計  ");
      assert.equal(await page.inputValue("#manager-name"),"季度合計");
      assert.equal(await page.inputValue("#manager-reference"),quoted(originalName)+"!M29:N31");
      await page.press("#manager-name","Escape");
      assert.equal(await picker.locator("option").count(),2);
      assert.equal(await page.inputValue("#address"),"M29:N31");
      await enterName("Sales_2026");
      await page.press("#manager-name","Enter");
      await ready();
      assert.equal(await picker.locator("option").count(),3);
      const namedCopy=path.join(directory,"named.xlsx");
      const {revision,sheet_ops,edits}=last();
      assert.equal(sheet_ops[0].name,"Sales_2026");
      assert.ok((await cli("save",[source,namedCopy],{revision,sheet_ops,edits})).saved);
      const reopened=await cli("read",[namedCopy],{go_to:"sales_2026",suggest_name:true});
      assert.deepEqual(reopened.selection,{sheet:original,row:29,column:13,bottom:31,right:14});
      await page.keyboard.press("Control+z"); await ready();
      assert.equal(await picker.locator("option").count(),2);
      await page.click("#home-tab");
      await page.click("#manage-names");
      assert.equal(await page.inputValue("#manager-name"),"");
      assert.equal(await page.textContent("#manager-title"),{"zh-TW":"名稱管理員",en:"Name Manager",ja:"名前の管理",ko:"이름 관리자"}[locale]);
      assert.ok(await manager.evaluate(m=>m.scrollWidth<=m.clientWidth && m.getBoundingClientRect().right<=innerWidth));
      assert.ok((await page.inputValue("#manager-reference")).endsWith("!M29:N31"));
      await page.fill("#manager-name","A1");
      await page.click("#manager-ok");
      await page.waitForFunction(()=>document.querySelector("#name-manager").open && document.querySelector("#manager-status").textContent);
      await page.fill("#manager-name","營收");
      await page.selectOption("#manager-scope",String(original));
      await page.click("#manager-ok"); await ready();
      assert.equal(await picker.locator("option").count(),3);
      assert.equal(await page.inputValue("#address"),"M29:N31");
      await page.keyboard.press("Control+F3");
      await page.selectOption("#manager-picker","營收");
      assert.ok(await page.isDisabled("#manager-scope"));
      await page.fill("#manager-reference",quoted(originalName)+"!A1:B3");
      await page.click("#manager-ok"); await ready();
      assert.ok((await picker.textContent()).includes("A1:B3"));
      await page.keyboard.press("Control+F3");
      await page.selectOption("#manager-picker","營收");
      await page.click("#manager-delete");
      assert.ok(await manager.isVisible());
      assert.ok(await page.textContent("#manager-status"));
      await page.click("#manager-delete"); await ready();
      assert.equal(await picker.locator("option").count(),2);
      await page.keyboard.press("Control+z"); await ready();
      assert.ok((await picker.textContent()).includes("A1:B3"));
      await page.keyboard.press("Control+y"); await ready();
      assert.equal(await picker.locator("option").count(),2);
      for (let i=0;i<3;i++) { await page.keyboard.press("Control+z"); await ready(); }
      assert.equal(await picker.locator("option").count(),2);
      await page.click("#file-tab");
      await page.keyboard.press("Control+g");
      await page.fill("#address","A1");
      await page.press("#address","Enter");
      await ready();
      const formula=page.locator("#input");
      const waitFormula=()=>page.waitForFunction(()=>document.activeElement.id==="input" && !document.querySelector("#formula-names"));
      await page.click("#home-tab");
      assert.equal(await page.textContent("#insert-name"),{"zh-TW":"插入名稱",en:"Paste Name",ja:"名前の貼り付け",ko:"이름 붙여넣기"}[locale]);
      await page.click("#insert-name");
      await page.click("#formula-ok");
      await waitFormula();
      assert.equal(await formula.inputValue(),"=AosSales");
      await formula.press("Escape");
      await formula.fill("42");
      assert.ok(await page.isDisabled("#insert-name"));
      await formula.fill("=SUM(old)+42");
      await formula.evaluate(el=>el.setSelectionRange(5,8));
      await formula.press("F3");
      assert.ok(await page.locator("#formula-names").evaluate(el=>el.scrollWidth<=el.clientWidth && el.getBoundingClientRect().right<=innerWidth));
      await page.fill("#formula-filter","missing");
      assert.ok(await page.isDisabled("#formula-ok"));
      await page.press("#formula-filter","Escape");
      await waitFormula();
      assert.deepEqual(await formula.evaluate(el=>[el.value,el.selectionStart,el.selectionEnd]),["=SUM(old)+42",5,8]);
      await formula.press("F3");
      await page.fill("#formula-filter","aos");
      assert.equal(await page.textContent("#formula-ref"),quoted(originalName)+"!M29:N31");
      await page.press("#formula-filter","Enter");
      await waitFormula();
      assert.deepEqual(await formula.evaluate(el=>[el.value,el.selectionStart]),["=SUM(AosSales)+42",13]);
      await formula.press("Enter");
      await ready();
      assert.equal(await cell(0,0).textContent(),"42");
      const formulaCopy=path.join(directory,"formula.xlsx");
      assert.ok((await cli("save",[source,formulaCopy],last())).saved);
      const loadedFormula=await cli("read",[formulaCopy]);
      const recalculated=loadedFormula.cells[0][0];
      assert.equal(recalculated.input,"=SUM(AosSales)+42");
      assert.equal(recalculated.display,"42");
      const edited=await cli("read",[formulaCopy],{revision:loadedFormula.revision,edits:[{sheet:original,row:29,column:13,input:"19"}]});
      assert.ok(!edited.error,edited.error);
      assert.equal(edited.cells[0][0].display,"61");
      await page.keyboard.press("Control+z"); await ready();
      assert.equal(await cell(0,0).textContent(),"");
      await page.click("#file-tab");
    }
    const plus = page.getByRole("button",{name:addName,exact:true});
    assert.equal(await plus.getAttribute("id"),"sheet-add");
    assert.ok(await plus.evaluate(b => b.classList.contains("aos-icon-action") && b.getBoundingClientRect().right<=innerWidth));
    await edit(0,0,"22");
    await plus.click();
    await activeName(added,expectedAdd);
    assert.equal(await page.inputValue("#address"),"A1");
    assert.ok(last().sheet_ops[0].edits.some(edit => edit.input==="22"));
    await edit(0,1,"="+quoted(originalName)+"!A1+1");
    assert.equal(await cell(0,1).textContent(),"23");
    await tab(original).dblclick();
    await page.waitForFunction(() => document.activeElement?.id === "sheet-name");
    await page.fill("#sheet-name","Unused");
    await page.press("#sheet-name","Escape");
    await activeName(original,originalName);
    await tab(original).focus();
    await page.keyboard.press("F2");
    for (const bad of [expectedAdd,"a/b","History"]) {
      await submit(bad);
      assert.ok(await page.locator("#sheet-name-dialog").evaluate(el=>el.open));
      assert.ok(await page.textContent("#sheet-name-error"));
    }
    const beforeKeys=requests.length;
    await page.press("#sheet-name","Shift+F11");
    assert.equal(requests.length,beforeKeys);
    await submit(newName);
    await renamed(original,newName);
    assert.equal(last().sheet_ops.at(-1).edits[0].input,"="+quoted(originalName)+"!A1+1");
    await page.keyboard.press("Control+z");
    await renamed(original,originalName);
    await page.keyboard.press("Control+y");
    await renamed(original,newName);
    await tab(added).click();
    await activeSheet(added);
    await cell(0,1).click();
    assert.equal(await cell(0,1).textContent(),"23");
    assert.ok((await page.inputValue("#input")).includes(quoted(newName)));
    await edit(0,2,"=B1*2");
    assert.equal(await cell(0,2).textContent(),"46");
    // 未存檔的表名與公式仍可由 A1 位址定位，移動不新增復原步驟。
    const address = page.locator("#address");
    const goto = async (ref,shortcut="Control+g")=>{
      if (shortcut) await page.keyboard.press(shortcut);
      else await address.click();
      assert.equal(await page.evaluate(()=>document.activeElement.id),"address");
      await address.fill(ref);
      await address.press("Enter");
      await ready();
    };
    assert.equal(await address.getAttribute("aria-label"),{"zh-TW":"移至儲存格或範圍",en:"Go to cell or range",ja:"セルまたは範囲に移動",ko:"셀 또는 범위로 이동"}[locale]);
    if (!fixture) {
      await goto("aossales");
      await activeSheet(original);
      assert.equal(await address.inputValue(),"M29:N31");
    }
    await goto(quoted(newName)+"!$A$1");
    await activeSheet(original);
    assert.equal(await page.inputValue("#input"),"22");
    await goto(quoted(expectedAdd)+"!M29:l$28","F5");
    await activeSheet(added);
    assert.equal(await address.inputValue(),"L28:M29");
    assert.equal(await cell(27,11).getAttribute("aria-selected"),"true");
    await goto("XFE1",null);
    assert.equal(await address.getAttribute("aria-invalid"),"true");
    await address.press("Escape");
    assert.equal(await address.inputValue(),"L28:M29");
    await goto("XFD1048576","Meta+g");
    assert.equal(await address.inputValue(),"XFD1048576");
    assert.ok(await page.isDisabled("#fill-up") && await page.isDisabled("#fill-left"));
    await goto("C1");
    assert.equal(await page.inputValue("#input"),"=B1*2");
    await page.keyboard.press("Control+z"); await ready();
    assert.equal(await cell(0,2).textContent(),"");
    await page.keyboard.press("Control+y"); await ready();
    assert.equal(await cell(0,2).textContent(),"46");
    // 尚未儲存的結構要隨搜尋、翻頁與另存送出。
    await page.keyboard.press("Control+f");
    await page.fill("#find-query","46");
    await page.press("#find-query","Enter");
    await page.waitForFunction(() => document.querySelectorAll("#find-results button").length>0);
    assert.ok(requests.some(body=>body.search && body.sheet_ops?.length===2));
    await page.press("#find-query","Escape");
    cancelSave=true;
    await saveCopy();
    assert.equal(writes.length,0);
    assert.ok((await page.textContent("#file")).includes("•"));
    await saveCopy();
    assert.ok(writes.at(-1).response.saved);
    assert.equal(await digest(source),originalHash);
    const reread = await cli("read",[copy],{sheet:added});
    assert.equal(reread.sheets[original].name,newName);
    assert.equal(reread.sheets.length,added+1);
    assert.ok(reread.cells[0][1].input.includes(quoted(newName)));
    assert.equal(reread.cells[0][2].display,"46");
    await page.keyboard.press("Control+z");
    await ready();
    assert.equal(await cell(0,2).textContent(),"");
    assert.ok(await page.isDisabled("#undo"));
    await page.keyboard.press("Control+y");
    await ready();
    await page.keyboard.press("Control+s");
    await ready();
    assert.ok(writes.at(-1).response.saved);
    assert.equal(writes.at(-1).body.sheet_ops,undefined);
    // 反向拖曳與 Shift 點選，焦點與多選狀態須一致。
    await cell(0,0).click();
    const startPoint=await cell(1,1).boundingBox(), endPoint=await cell(0,0).boundingBox();
    await page.mouse.move(startPoint.x+12,startPoint.y+12);
    await page.mouse.down();
    await page.mouse.move(endPoint.x+12,endPoint.y+12,{steps:6});
    await page.mouse.up();
    assert.equal(await page.inputValue("#address"),"A1:B2");
    assert.equal(await page.locator('td[aria-selected=true]').count(),4);
    const labelsForSummary={"zh-TW":["平均","計數","加總","數值筆數","最小值","最大值"],en:["Average","Count","Sum","Numbers","Min","Max"],ja:["平均","データの個数","合計","数値の個数","最小値","最大値"],ko:["평균","개수","합계","숫자 개수","최솟값","최댓값"]}[locale];
    async function checkSummary(values) {
      const n=values[3];
      await page.waitForFunction(count=>document.querySelector("#range-summary").children.length===count,n===1?23:25);
      const bar=page.locator("#range-summary");
      const buttons=await bar.locator("button").allTextContents();
      assert.deepEqual(buttons.splice(-4),["COUNT >0 "+n,"SUM >0 "+values[2],"COUNT <0 0","SUM <0 0"]);
      assert.match(buttons.pop(),/^COUNTBLANK [0-9,]+$/);
      assert.deepEqual(buttons.slice(0,6),values.map((v,i)=>labelsForSummary[i]+" "+v));
      const quartiles=[null,[23,23,23],[28.75,34.5,40.25],[21,30,36],[12,21,30]][n];
      const [low,,upper]=quartiles, width=upper-low;
      assert.deepEqual(buttons.splice(-4),["MAX−MIN "+(values[5]-values[4]),"IQR "+width,
        "Q1−1.5×IQR "+(low-1.5*width),"Q3+1.5×IQR "+(upper+1.5*width)]);
      assert.deepEqual(buttons.slice(-3),quartiles.map((v,i)=>["Q1","MEDIAN","Q3"][i]+" "+v));
      const high=[null,[23,23,23],[43.7,44.85,45.77],[39.6,40.8,41.76],[30,30,30]][n];
      assert.deepEqual(buttons.slice(-6,-3),high.map((v,i)=>["P90","P95","P99"][i]+" "+v));
      const squares=[0,0,264.5,456,324][n];
      for (const [i,prefix] of (n===1?["STDEV.P"]:["STDEV.P","STDEV.S"]).entries()){
        const variance=buttons[(n===1?7:8)+i];
        assert.ok(variance.startsWith((i?"VAR.S":"VAR.P")+" "));
        assert.ok(Math.abs(Number(variance.slice(6))-squares/(n-i))<1e-10);
        assert.ok(buttons[6+i].startsWith(prefix+" "));
        assert.ok(Math.abs(Number(buttons[6+i].slice(8))-Math.sqrt(squares/(n-i)))<1e-10);
      }
      assert.ok(await bar.evaluate(el=>el.scrollWidth<=el.clientWidth && el.getBoundingClientRect().right<=innerWidth));
    }
    await checkSummary([23,1,23,1,23,23]);
    await page.keyboard.press("Escape");
    assert.ok(await page.isHidden("#range-summary"));
    assert.equal(await page.locator('td[aria-selected=true]').count(),1);
    // 點標題、鍵盤與位址欄都選取完整範圍，只繪製目前頁面。
    const axisAddress=async (ref,count)=>{
      assert.equal(await page.inputValue("#address"),ref);
      assert.equal(await page.locator("td[aria-selected=true]").count(),count);
    };
    await page.locator("#columns th").nth(4).click();
    await axisAddress("D:D",28);
    await page.waitForFunction(()=>document.querySelector("#range-summary").children.length===3);
    const counters=page.locator("#range-summary button");
    assert.deepEqual(await counters.allTextContents(),[labelsForSummary[1]+" 0",labelsForSummary[3]+" 0","COUNTBLANK "+new Intl.NumberFormat(locale).format(1048576)]);
    await counters.last().click(); await ready();
    assert.equal(clipboard,"1048576");
    await counters.last().click({modifiers:["Shift"]}); await ready();
    assert.equal(clipboard,"=COUNTBLANK("+quoted(reread.sheets[added].name)+"!$D$1:$D$1048576)");
    const previousClipboard=clipboard;
    rejectCopy=true;
    await counters.nth(1).click();
    await page.waitForFunction(()=>/無法複製|Cannot copy|範囲を縮小|범위를 줄여/.test(document.querySelector("#file-state").textContent));
    rejectCopy=false;
    assert.equal(clipboard,previousClipboard);
    assert.equal(await counters.nth(1).textContent(),labelsForSummary[3]+" 0");
    await counters.nth(1).click(); await ready();
    assert.equal(clipboard,"0");
    assert.doesNotMatch(await page.textContent("#file-state"),/無法複製|Cannot copy|範囲を縮小|범위를 줄여/);
    await page.locator("#columns th").nth(2).click();
    await axisAddress("B:B",28);
    assert.equal(await page.locator("#columns th[aria-selected=true]").count(),1);
    await checkSummary([23,1,23,1,23,23]);
    await page.locator("#columns th").nth(3).click({modifiers:["Shift"]});
    await axisAddress("B:C",56);
    await checkSummary([34.5,2,69,2,23,46]);
    await page.locator("#range-summary button").nth(15).click();
    await ready();
    assert.equal(clipboard,"40.25");
    await page.locator("#range-summary button").nth(7).click();
    await ready();
    assert.ok(Math.abs(Number(clipboard)-Math.sqrt(264.5))<1e-12);
    const p95=page.locator("#range-summary button").nth(11);
    await p95.click({modifiers:["Shift"]}); await ready();
    assert.equal(clipboard,"=PERCENTILE.INC("+quoted(reread.sheets[added].name)+"!$B$1:$C$1048576,0.95)");
    await p95.click(); await ready();
    assert.ok(Math.abs(Number(clipboard)-44.85)<1e-10);
    const variance=page.locator("#range-summary button").nth(9);
    await variance.click({modifiers:["Shift"]}); await ready();
    assert.equal(clipboard,"=VAR.S("+quoted(reread.sheets[added].name)+"!$B$1:$C$1048576)");
    await variance.click(); await ready();
    assert.ok(Math.abs(Number(clipboard)-264.5)<1e-10);
    const average=page.locator("#range-summary button").first();
    await average.click({modifiers:["Shift"]}); await ready();
    assert.equal(clipboard,"=AVERAGE("+quoted(reread.sheets[added].name)+"!$B$1:$C$1048576)");
    assert.ok((await average.getAttribute("title")).includes(clipboard));
    await average.click(); await ready();
    assert.equal(clipboard,"34.5");
    assert.equal(await page.inputValue("#address"),"B:C");
    assert.ok((await average.textContent()).startsWith("✓"));
    await page.keyboard.press("Delete");
    assert.equal(await cell(0,1).textContent(),"23");
    assert.equal(await cell(0,2).textContent(),"46");
    assert.ok(await page.isDisabled("#fill-down"));
    await page.locator("#rows th").nth(1).click();
    await axisAddress("2:2",12);
    await page.locator("#rows th").first().click({modifiers:["Shift"]});
    await axisAddress("1:2",24);
    assert.equal(await page.locator("#rows th[aria-selected=true]").count(),2);
    await page.keyboard.press("Escape");
    await cell(0,1).click();
    await page.keyboard.press("Shift+Space");
    await axisAddress("1:1",12);
    await page.keyboard.press("Control+Space");
    await axisAddress("B:B",28);
    await page.keyboard.press("Control+a");
    await axisAddress("A1:XFD1048576",336);
    await checkSummary([34.5,2,69,2,23,46]);
    await page.keyboard.press("Escape");
    await page.locator("#columns th").first().click();
    await axisAddress("A1:XFD1048576",336);
    await goto("C:B");
    await axisAddress("B:C",56);
    await page.keyboard.press("Shift+ArrowLeft");
    await axisAddress("A:C",84);
    await goto("28:28");
    await page.keyboard.press("Shift+ArrowDown"); await ready();
    await axisAddress("28:29",12);
    await goto("A1");
    assert.equal(await page.locator("th[aria-selected=true]").count(),0);
    await cell(0,0).click();
    await cell(0,1).click({modifiers:["Shift"]});
    assert.equal(await page.inputValue("#address"),"A1:B1");
    // 從畫面最後一格跨過水平與垂直分頁，整批修改只佔一個復原步驟。
    await edit(27,11,"舊值");
    await cell(27,11).click();
    gridPacket=null; clipboard = '12\t30\r\n"北\t區"\t=L28+M28\r\n';
    await page.keyboard.press("Control+v");
    await page.waitForFunction(()=>document.querySelector("#file-state").textContent.includes("L28:M29"));
    assert.equal(await cell(27,11).textContent(),"12");
    assert.equal(await page.locator(".pasted").count(),1);
    // 資料邊界須反映未存檔的貼上，跨頁後仍以原本的儲存格為選取起點。
    async function navigate(key,ref) {
      await page.keyboard.press(key);
      await ready();
      assert.equal(await page.inputValue("#address"),ref,key);
      assert.equal(await page.evaluate(()=>document.activeElement.tagName),"TD");
    }
    await navigate("Control+Shift+ArrowRight","L28:M28");
    await navigate("Control+Shift+ArrowDown","L28:M29");
    await checkSummary([28,4,84,3,12,42]);
    await navigate("Control+ArrowUp","M28");
    await navigate("Control+ArrowLeft","L28");
    await navigate("Control+Home","A1");
    await navigate("Control+ArrowRight","B1");
    await navigate("Control+ArrowRight","C1");
    await navigate("Control+ArrowRight","XFD1");
    await navigate("Control+ArrowLeft","C1");
    await navigate("Control+Shift+End","C1:M29");
    await navigate("Control+Shift+Home","A1:C1");
    await navigate("Meta+End","M29");
    await navigate("Control+ArrowDown","M1048576");
    await navigate("Control+ArrowUp","M29");
    await navigate("Control+ArrowLeft","L29");
    await navigate("Control+ArrowUp","L28");
    async function selectAcrossPages() {
      await page.keyboard.press("Shift+ArrowRight"); await ready();
      assert.equal(await page.inputValue("#address"),"L28:M28");
      await page.keyboard.press("Shift+ArrowDown"); await ready();
      assert.equal(await page.inputValue("#address"),"L28:M29");
      assert.equal(await cell(0,0).textContent(),"42");
    }
    await selectAcrossPages();
    await checkSummary([28,4,84,3,12,42]);
    await page.keyboard.press("Control+d"); await ready();
    assert.equal(await page.inputValue("#address"),"L28:M29");
    assert.equal(await cell(0,0).textContent(),"30");
    await checkSummary([21,4,84,4,12,30]);
    await page.keyboard.press("Control+z"); await ready();
    assert.equal(await page.inputValue("#address"),"L28:M29");
    assert.equal(await cell(0,0).textContent(),"42");
    gridPacket=null; clipboard="";
    await page.keyboard.press("Control+c"); await ready();
    await page.waitForFunction(()=>!document.querySelector("#open").disabled);
    assert.equal(clipboard,'12\t30\n"北\t區"\t42');
    assert.ok(JSON.parse(gridPacket).tsv.endsWith("=L28+M28"));
    await tab(original).click(); await activeSheet(original);
    await cell(4,2).click();
    await page.keyboard.press("Control+v"); await ready();
    assert.equal(await cell(5,3).textContent(),"42");
    await cell(5,3).click();
    assert.equal(await page.inputValue("#input"),"=C5+D5");
    await page.keyboard.press("Control+z"); await ready();
    await cell(27,11).click();
    await page.keyboard.press("Control+v");
    await page.waitForFunction(()=>document.querySelector("#file-state").textContent.includes("L28:M29"));
    assert.equal(await cell(27,11).textContent(),"12");
    await selectAcrossPages();
    await page.keyboard.press("Control+z"); await ready();
    await tab(added).click(); await activeSheet(added);
    await cell(27,11).click(); await selectAcrossPages();
    rejectCopy=true;
    await page.keyboard.press("Control+x"); await ready();
    await page.waitForFunction(()=>/無法複製|Cannot copy|範囲を縮小|범위를 줄여/.test(document.querySelector("#file-state").textContent));
    assert.equal(await cell(0,0).textContent(),"42");
    rejectCopy=false;
    await page.keyboard.press("Control+x");
    await page.waitForFunction(()=>document.querySelector("#address").value==="L28" && !document.querySelector("#open").disabled);
    assert.equal(await cell(27,11).textContent(),"");
    await page.keyboard.press("Control+z"); await ready();
    assert.equal(await cell(27,11).textContent(),"12");
    await selectAcrossPages();
    await page.keyboard.press("Delete"); await ready();
    assert.equal(await cell(27,11).textContent(),"");
    await page.keyboard.press("Control+z"); await ready();
    assert.equal(await cell(27,11).textContent(),"12");
    await page.keyboard.press("Control+z"); await ready();
    assert.equal(await cell(27,11).textContent(),"舊值");
    await page.keyboard.press("Control+y"); await ready();
    assert.equal(await cell(27,11).textContent(),"12");
    await page.keyboard.press("Control+s"); await ready();
    const block = async()=> (await cli("read",[copy],{sheet:added,row:28,column:12})).cells;
    let cells = await block();
    assert.equal(cells[0][1].display,"30");
    assert.equal(cells[1][0].input,"北\t區");
    assert.equal(cells[1][1].display,"42");
    await page.keyboard.press("Control+z"); await ready();
    await page.keyboard.press("Control+s"); await ready();
    cells = await block();
    assert.equal(cells[0][0].input,"舊值");
    assert.equal(cells[1][1].input,"");
    await page.keyboard.press("Control+y"); await ready();
    gridPacket=null; clipboard = "1\t2\n3";
    await page.click("#home-tab"); await page.click("#paste");
    await page.waitForFunction(()=>/欄數|Cannot paste|貼り付けできません|붙여넣을 수 없습니다/.test(document.querySelector("#file-state").textContent));
    assert.equal(await cell(27,11).textContent(),"12");
    await page.keyboard.press("Control+s"); await ready();
    assert.equal((await block())[1][1].display,"42");
    await cell(1,1).click();
    gridPacket=null; clipboard = "a\tb\nc";
    await page.focus("#input");
    await page.keyboard.press("Control+v");
    await page.waitForFunction(()=>document.querySelector("#input").value==="a\tb\nc");
    await page.press("#input","Enter"); await ready();
    await cell(1,1).click(); await page.keyboard.press("Control+c"); await ready();
    assert.equal(clipboard,'"a\tb\nc"');
    await cell(2,1).click(); await page.keyboard.press("Control+v"); await ready();
    assert.equal(await page.inputValue("#input"),"a\tb\nc");
    assert.equal(await cell(2,2).textContent(),"");
    // 更改複製來源後仍貼上舊的計算結果，文字公式不能被重新執行。
    await edit(20,0,"=6*7");
    await edit(20,1,'="=A1"');
    await cell(20,0).click();
    await cell(20,1).click({modifiers:["Shift"]});
    await page.keyboard.press("Control+c"); await ready();
    await edit(20,0,"=1+1");
    await cell(21,0).click();
    await page.keyboard.press("Control+Shift+v"); await ready();
    assert.equal(await cell(21,0).textContent(),"42");
    assert.equal(await cell(21,0).getAttribute("data-formula"),"false");
    assert.equal(await cell(21,1).textContent(),"=A1");
    assert.equal(await cell(21,1).getAttribute("data-formula"),"false");
    await page.keyboard.press("Control+z"); await ready();
    assert.equal(await cell(21,0).textContent(),"");
    await page.keyboard.press("Control+y"); await ready();
    await cell(22,0).click();
    await page.click("#home-tab");
    const valueName={"zh-TW":"只貼上值",en:"Paste values",ja:"値のみ貼り付け",ko:"값만 붙여넣기"}[locale];
    const pasteValues=page.getByRole("button",{name:valueName,exact:true});
    assert.ok(await pasteValues.evaluate(b=>b.classList.contains("aos-icon-action") && b.getBoundingClientRect().right<=innerWidth));
    await pasteValues.click(); await ready();
    assert.equal(await cell(22,0).textContent(),"42");
    await cell(22,5).click();
    await page.click("#home-tab");
    const transpose=page.locator("#transpose");
    assert.ok(await transpose.evaluate(b=>b.classList.contains("aos-icon-action") && b.getBoundingClientRect().right<=innerWidth));
    await transpose.click(); await ready();
    assert.equal(await cell(22,5).textContent(),"42");
    assert.equal(await cell(23,5).textContent(),"=A1");
    assert.equal(await cell(23,5).getAttribute("data-formula"),"true");
    await page.keyboard.press("Control+z"); await ready();
    assert.equal(await cell(22,5).textContent(),"");
    assert.equal(await cell(23,5).textContent(),"");
    await page.keyboard.press("Control+y"); await ready();
    assert.equal(await cell(23,5).textContent(),"=A1");
    await page.keyboard.press("Control+z"); await ready();
    gridPacket=null;
    for(const [id,text] of [["paste","\t19"],["values","\t00123"],["transpose","\n19"]]){
      await cell(22,0).click();
      await page.click("#home-tab");
      clipboard=text;
      const action=page.locator("#"+id);
      assert.match(await action.getAttribute("aria-description"),/^Shift · .+/);
      await action.click({modifiers:["Shift"]}); await ready();
      assert.equal(await cell(22,0).textContent(),"42");
      assert.equal(await cell(22,1).textContent(),id==="values"?"00123":"19");
      await page.keyboard.press("Control+z"); await ready();
      assert.equal(await cell(22,0).textContent(),"42");
      assert.equal(await cell(22,1).textContent(),"=A1");
    }
    gridPacket=null; clipboard="=A1\t00123\t-12.5\t+2+3";
    await cell(23,0).click();
    await page.keyboard.press("Control+Shift+v"); await ready();
    assert.equal(await cell(23,0).textContent(),"=A1");
    assert.equal(await cell(23,0).getAttribute("data-formula"),"false");
    assert.equal(await cell(23,1).textContent(),"00123");
    assert.equal(await cell(23,2).textContent(),"-12.5");
    assert.equal(await cell(23,3).textContent(),"+2+3");
    await page.keyboard.press("Control+z"); await ready();
    assert.equal(await cell(23,0).textContent(),"");
    await page.keyboard.press("Control+y"); await ready();
    const literals = ["=A1","00123",'"引號"',"TRUE"];
    for (const [i,label] of literals.entries()) {
      await edit(16,i,"'"+label);
      await cell(16,i).click(); await page.keyboard.press("Control+c"); await ready();
      assert.equal(clipboard,i===2 ? '"""引號"""' : label);
      await cell(17,i).click(); await page.keyboard.press("Control+v"); await ready();
      assert.equal(await cell(17,i).textContent(),label);
      await page.keyboard.press("Control+x"); await ready();
      await cell(18,i).click(); await page.keyboard.press("Control+v"); await ready();
      assert.equal(await cell(18,i).textContent(),label);
      assert.equal(await cell(18,i).getAttribute("data-formula"),"false");
      if (!i && !fixture) {
        assert.ok(await page.isDisabled("#insert-name"));
        await page.keyboard.press("F3");
        assert.equal(await page.locator("#formula-names").count(),0);
        assert.equal(await page.inputValue("#input"),"=A1");
      }
      assert.equal(await cell(17,i).textContent(),"");
    }
    await edit(4,3,"=C5+$B$1+B$1+$B5");
    await cell(4,3).click(); await page.keyboard.press("Control+c"); await ready();
    await cell(5,4).click(); await page.keyboard.press("Control+v"); await ready();
    assert.equal(await page.inputValue("#input"),"=D6+$B$1+C$1+$B6");
    assert.equal(await cell(5,4).getAttribute("data-formula"),"true");
    await page.keyboard.press("Control+z"); await ready();
    await page.keyboard.press("Control+y"); await ready();
    assert.equal(await page.inputValue("#input"),"=D6+$B$1+C$1+$B6");
    assert.equal(await cell(5,4).getAttribute("data-formula"),"true");
    // 另一個應用程式複製完全相同的內容，不可沿用之前的來源位址。
    gridPacket=null; clipboard="=C5+$B$1+B$1+$B5";
    await cell(6,4).click(); await page.keyboard.press("Control+v"); await ready();
    assert.equal(await page.inputValue("#input"),"=C5+$B$1+B$1+$B5");
    await cell(4,3).click(); await page.keyboard.press("Control+x"); await ready();
    await cell(7,4).click(); await page.keyboard.press("Control+v"); await ready();
    assert.equal(await page.inputValue("#input"),"=C5+$B$1+B$1+$B5");
    await cell(0,0).click();
    assert.ok(await page.isDisabled("#fill-down") && await page.isDisabled("#fill-right"));
    await page.click("#home-tab");
    const fillNames = {"zh-TW":["向下填滿","向右填滿","向上填滿","向左填滿"],en:["Fill down","Fill right","Fill up","Fill left"],
      ja:["下方向へコピー","右方向へコピー","上方向へコピー","左方向へコピー"],ko:["아래쪽 채우기","오른쪽 채우기","위쪽 채우기","왼쪽 채우기"]}[locale];
    for (const [i,id] of ["fill-down","fill-right","fill-up","fill-left"].entries()) {
      const button = page.getByRole("button",{name:fillNames[i],exact:true});
      assert.equal(await button.getAttribute("id"),id);
      assert.ok(await button.evaluate(b=>b.classList.contains("aos-icon-action") && b.getBoundingClientRect().right<=innerWidth));
    }
    await edit(17,6,"10");
    await edit(18,6,"15");
    await cell(17,6).click();
    await cell(20,6).click({modifiers:["Shift"]});
    await page.hover("#fill-down");
    assert.match(await page.locator(".aos-icon-hint").textContent(),/Shift/);
    await page.click("#fill-down",{modifiers:["Shift"]}); await ready();
    assert.equal(await cell(20,6).textContent(),"25");
    assert.equal(await cell(19,6).textContent(),"20");
    await page.keyboard.press("Control+z"); await ready();
    assert.equal(await cell(20,6).textContent(),"");
    assert.equal(await cell(18,6).textContent(),"15");
    await page.keyboard.press("Control+y"); await ready();
    assert.equal(await cell(20,6).textContent(),"25");
    await edit(16,5,"=$A17+F$1");
    await cell(16,5).click();
    await cell(14,5).click({modifiers:["Shift"]});
    await page.click("#fill-up"); await ready();
    await cell(14,5).click();
    assert.equal(await page.inputValue("#input"),"=$A15+F$1");
    await cell(14,3).click({modifiers:["Shift"]});
    await page.click("#fill-left"); await ready();
    await cell(14,3).click();
    assert.equal(await page.inputValue("#input"),"=$A15+D$1");
    await page.keyboard.press("Control+z"); await ready();
    assert.equal(await cell(14,3).textContent(),"");
    await page.keyboard.press("Control+y"); await ready();
    await edit(9,0,"7");
    await edit(9,1,"=A10+$A$10");
    await cell(11,1).click();
    await cell(9,0).click({modifiers:["Shift"]});
    await page.click("#fill-down"); await ready();
    assert.equal(await page.inputValue("#address"),"A10:B12");
    assert.equal(await cell(11,1).textContent(),"14");
    await cell(11,1).click();
    assert.equal(await page.inputValue("#input"),"=A12+$A$10");
    await cell(11,3).click({modifiers:["Shift"]});
    await page.keyboard.press("Control+r"); await ready();
    assert.equal(await cell(11,3).textContent(),"28");
    await page.keyboard.press("Control+s"); await ready();
    assert.ok(writes.at(-1).response.saved);
    const persisted = (await cli("read",[copy],{sheet:added})).cells;
    assert.equal(persisted[14][3].input,"=$A15+D$1");
    assert.equal(persisted[11][3].input,"=C12+$A$10");
    assert.deepEqual(persisted[18].slice(0,4).map(c=>c.display),literals);
    assert.equal(persisted[18][0].formula,false);
    assert.equal(persisted[21][0].input,"42");
    assert.equal(persisted[22][1].formula,false);
    assert.equal(persisted[23][0].formula,false);
    assert.equal(persisted[23][1].display,"00123");
    await page.keyboard.press("Control+z"); await ready();
    assert.equal(await cell(11,3).textContent(),"");
    await page.keyboard.press("Control+y"); await ready();
    assert.equal(await cell(11,3).textContent(),"28");
    await cell(11,4).click();
    await page.click("#fill-right"); await ready();
    assert.equal(await cell(11,4).textContent(),"35");
    await cell(12,0).click();
    await page.keyboard.press("Meta+d"); await ready();
    assert.equal(await cell(12,0).textContent(),"7");
    await page.click("#file-tab");
    await page.keyboard.press("Shift+F11");
    await activeSheet(added+1);
    await page.keyboard.press("Control+z");
    await activeSheet(added);
    await page.keyboard.press("Control+y");
    await activeSheet(added+1);
    const currentDisk = await cli("read",[copy]);
    assert.ok((await cli("update",[copy],{revision:currentDisk.revision,edits:[{sheet:added,row:2,column:1,input:"外部更新"}]})).saved);
    await page.keyboard.press("Control+s");
    await ready();
    assert.ok(writes.at(-1).response.error);
    assert.ok((await page.textContent("#file")).includes("•"));
    await page.click("#open");
    await page.click("#cancel");
    await activeSheet(added+1);
    await page.click("#open");
    await page.click("#discard");
    await activeSheet(original);
    assert.equal(await tab(original).textContent(),originalName);
    // 從新分頁複製到只有一個分頁的活頁簿，驗證來源檔已關閉時的兩種貼上。
    await page.keyboard.press("Shift+F11"); await activeSheet(added);
    await edit(0,0,"=6*7"); await edit(0,1,'="00123"');
    await cell(0,0).click(); await cell(0,1).click({modifiers:["Shift"]});
    await page.keyboard.press("Control+c"); await ready();
    assert.equal(clipboard,"42\t00123");
    await page.click("#file-tab"); await page.click("#new"); await page.click("#discard"); await activeSheet(0);
    await cell(1,0).click(); await page.keyboard.press("Control+Shift+v"); await ready();
    assert.equal(await cell(1,0).textContent(),"42");
    assert.equal(await cell(1,0).getAttribute("data-formula"),"false");
    assert.equal(await cell(1,1).textContent(),"00123");
    await cell(2,0).click(); await page.keyboard.press("Control+v"); await ready();
    assert.equal(await cell(2,0).getAttribute("data-formula"),"true");
    assert.equal(await cell(2,0).textContent(),"42");
    assert.deepEqual(errors,[]);
    console.log(locale+" 工作表按鍵、圖示、輸入順序、跨表公式、滑鼠及鍵盤選取、跨頁複製與貼上、四向填滿、復原／重做、搜尋、儲存與衝突通過");
  } finally { await page.close(); }
}

(async () => {
  const browser = await (process.env.OFFICE_TEST_BROWSER === "webkit" ? webkit : chromium).launch(process.env.OFFICE_TEST_BROWSER === "webkit" ? {executablePath:process.env.OFFICE_WEBKIT_PATH} : {});
  const before = fixture ? await digest(fixture) : null;
  try {
    for (const locale of (process.env.OFFICE_TEST_LOCALES || "zh-TW").split(",")) {
      const dir = await fs.mkdtemp(path.join(path.resolve(workspace),"tabs-"));
      try { await test(browser,dir,locale); } finally { await fs.rm(dir,{recursive:true,force:true}); }
    }
    if (fixture) assert.equal(await digest(fixture),before);
  } finally { await browser.close(); }
})().catch(error=>{console.error(error);process.exitCode=1;});
