"use strict";
// 以正式編輯器及 CLI 測試取消、匯出與復原。僅模擬原生選檔器。
const assert = require("node:assert/strict");
const {execFile} = require("node:child_process");
const fs = require("node:fs/promises");
const path = require("node:path");
const [binary, root] = process.argv.slice(2);
const load = file => fs.readFile(path.join(__dirname,"..",file),"utf8");
async function check(browser,kind,locale) {
  const page = await browser.newPage({locale,viewport:{width:760,height:640}});
  const sheet = kind==="xlsx", dir = sheet?"spreadsheet":"office", src = sheet?"-":kind;
  const output = path.resolve(root,locale+kind+".pdf");
  const errors=[], requests=[];
  page.on("pageerror",e=>errors.push(e.message));
  try {
    await page.exposeFunction("bridge",async raw=>{
      const [command,body]=raw.split("\n");
      if (command==="status") return JSON.stringify({docx:true,pptx:true});
      const pdf=command===(sheet?"sheet-pdf":"pdf");
      if (pdf && requests.push(JSON.parse(body))===1) return "C";
      const args=["--"+dir+"-ui",pdf?"pdf":"read",src,...(pdf?[output]:[]),"--stdin"];
      return new Promise((resolve,reject)=>{
        const child=execFile(binary,args,{maxBuffer:6000000},(e,out)=>e?reject(e):resolve(out));
        child.stdin.end(body||"{}");
      });
    });
    const html=(await load("apps/"+dir+"/index.html"))
      .replace("/* AGENTIC_OFFICE_CHROME */",await load("apps/office-suite/ribbon.css"))
      .replace("<!-- AGENTIC_OFFICE_FIND -->",await load("apps/office-suite/find.html"))
      .replace("<body>",'<body data-office-format="'+kind+'">');
    await page.setContent(html);
    await page.evaluate(()=>{window.webkit={messageHandlers:{documentEditor:{postMessage:v=>window.bridge(v)}}};});
    for(const script of ["apps/"+dir+"/"+(sheet?"sheet":"office")+".bundle.js","linux/webview/controls.js"])
      await page.addScriptTag({content:await load(script)});
    if(!sheet) await page.click(kind==="pptx"?"#slides":"#word");
    await page.waitForSelector("#pdf:enabled");
    const input=sheet?"#input":"#text";
    await page.fill(input,"Draft");
    if (!sheet) {
      // 草稿不可繼續顯示舊的頁面內容或翻頁控制。
      assert(await page.locator("#paper").isHidden());
      assert(await page.locator("#prev-page").isHidden());
      assert(await page.locator("#preview-panel .primary").isVisible());
    }
    await page.click("#file-tab");
    await page.click("#pdf");
    await page.waitForSelector("#pdf:enabled");
    assert.equal(await page.inputValue(input),"Draft");
    await page.click("#pdf");
    const status=page.locator(sheet?"#file-state":"#state");
    await page.waitForSelector("#pdf:enabled");
    assert.match(await status.textContent(),/PDF ✓/);
    assert.equal(requests.length,2);
    assert.deepEqual(requests[0].edits,requests[1].edits);
    assert.equal(requests[1].edits[0][sheet?"input":"text"],"Draft");
    assert.equal((await fs.readFile(output)).subarray(0,5).toString(),"%PDF-");
    await page.click("#undo");
    await page.waitForFunction(id=>document.querySelector(id).value==="",input);
    assert.deepEqual(errors,[]);
    console.log(kind,locale,"取消、匯出與復原通過");
  } catch(e) {
    console.error(kind,locale,errors,await page.locator(sheet?"#file-state":"#state").textContent());
    throw e;
  } finally { await page.close(); }
}
(async()=>{
  const browser=await require("playwright")[process.env.OFFICE_TEST_BROWSER||"chromium"].launch();
  try {
    for(const locale of (process.env.OFFICE_TEST_LOCALES||"zh-TW").split(","))
      for(const kind of ["docx","pptx","xlsx"]) await check(browser,kind,locale);
  } finally {await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
