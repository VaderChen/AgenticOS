"use strict";
// 由 spreadsheet_split_gui_smoke.cjs 共用的 WebView、實際 XLSX 與本機通訊執行。
const assert=require("node:assert/strict");
exports.fixture=()=>[
  ["門市","商品","數量"],["North","'001","24","既有門市"],["南店","'001","36"],
  ["　north ","'001","=H11*2"],["North","'002","12"],["南店","'001","60"]
].flatMap((line,r)=>line.map((input,c)=>({sheet:0,row:r+10,column:c+6,input})));

exports.check=async({page,locale,ready,enable,cell,shot})=>{
  await page.fill("#address","F10:H15");
  await page.press("#address","Enter");
  await ready();
  await page.waitForFunction(()=>document.querySelector("#address").value==="F10:H15");
  if(locale==="zh-TW"){
    await page.click("#office-search");
    await page.fill("#command-query","不重複清單");
    await page.press("#command-query","Enter");
  }else await page.click("#distinct-rows");
  const button="#split-apply",warning="#split-warning:visible";
  const output=()=>page.locator("#split-rows td").allTextContents();
  const fields="#distinct-columns input";
  await page.waitForSelector(warning);
  assert.equal(await page.evaluate(()=>document.activeElement.id),"distinct-keep");
  assert.equal(await page.inputValue("#split-destination"),"I10");
  assert.equal(await page.locator(fields+":checked").count(),3);
  assert.equal(await page.locator("#split-rows tr").count(),6);
  assert(await page.isDisabled(button));
  await page.check("#split-overwrite");
  await page.click("#distinct-toggle");
  assert(await page.isDisabled(button));
  assert.equal(await page.locator(fields+":checked").count(),0);
  assert(!(await page.isChecked("#split-overwrite")));
  await page.click("#distinct-toggle");
  await page.check("#distinct-header");
  assert((await page.innerText("#distinct-columns")).includes("商品"));
  await page.uncheck(fields+'[value="8"]');
  await page.check("#distinct-case");
  await page.check("#split-trim");
  await page.waitForSelector(warning);
  assert.equal(await page.locator("#split-rows tr").count(),4);
  await page.check("#split-overwrite");
  await page.selectOption("#distinct-keep","last");
  await page.waitForSelector(warning);
  assert(await page.isDisabled(button));
  assert.equal(await page.locator("#split-rows del").textContent(),"既有門市");
  assert.deepEqual(await page.locator("#split-rows th").allTextContents(),["10 → 10","13 → 11","14 → 12","15 → 13"]);
  if(locale==="zh-TW"){
    assert(await page.evaluate(()=>document.querySelector("#split-apply").getBoundingClientRect().bottom<=
      document.querySelector("#split-dialog").getBoundingClientRect().bottom));
  }
  await shot("distinct");
  await page.fill("#split-destination","F11");
  await page.waitForFunction(()=>document.querySelector("#split-message").textContent.length>0);
  assert(await page.isDisabled(button));
  assert(await page.isHidden("#split-warning"));
  await page.fill("#split-destination","I16");
  await enable();
  assert.deepEqual(await output(),["門市","商品","數量","　north ","001","48","North","002","12","南店","001","60"]);
  await page.selectOption("#distinct-keep","single");
  await enable();
  assert.deepEqual(await output(),["門市","商品","數量","North","002","12"]);
  await page.setViewportSize({width:344,height:440});
  assert(await page.evaluate(()=>{const d=document.querySelector("#split-dialog");
    return d.scrollWidth<=d.clientWidth+1 && d.getBoundingClientRect().width<=innerWidth;}));
  await shot("distinct-narrow");
  await page.setViewportSize({width:1056,height:478});
  await page.click(button);await ready();
  assert.equal(await cell(17,10).textContent(),"002");
  assert.equal(await cell(13,8).textContent(),"48");
  await page.click("#undo");await ready();
  assert.equal(await cell(17,10).textContent(),"");
  await page.click("#redo");await ready();
  assert.equal(await cell(17,10).textContent(),"002");
  await page.click("#undo");await ready();
  await page.click("#distinct-rows");
  await page.waitForSelector("#split-dialog[open]");
  await page.keyboard.press("Escape");
  await page.waitForFunction(()=>!document.querySelector("#split-dialog[open],#distinct-columns input,#split-rows td"));
};

// 將預覽套用至另一頁，重新開啟存檔確認原公式與結果值仍各自獨立。
exports.save=async({page,ready,enable,cell,read})=>{
  await page.fill("#address","F10:H15");
  await page.press("#address","Enter");
  await ready();
  await page.waitForFunction(()=>document.querySelector("#address").value==="F10:H15");
  await page.click("#distinct-rows");
  await page.check("#distinct-header");
  await page.uncheck('#distinct-columns input[value="8"]');
  await page.check("#distinct-case");
  await page.check("#split-trim");
  await page.selectOption("#distinct-keep","last");
  await page.fill("#split-destination","M29");
  await enable();
  await page.click("#split-apply");await ready();
  assert.equal(await page.inputValue("#address"),"M29");
  assert.equal(await cell(2,3).textContent(),"48");
  await page.click("#quick-save");await ready();
  const result=read(29,13),original=read(1,1);
  assert.deepEqual(result.slice(0,4).map(r=>r.slice(0,3).map(c=>c.display)),[
    ["門市","商品","數量"],["　north ","001","48"],["North","002","12"],["南店","001","60"]]);
  assert(!result[1][2].formula);
  assert(original[12][7].formula);
  assert.equal(original[10][8].display,"既有門市");
  await page.click("#undo");await ready();
  assert.equal(await cell(2,3).textContent(),"");
  await page.click("#redo");await ready();
  assert.equal(await cell(2,3).textContent(),"48");
};
if(require.main===module) require("./spreadsheet_split_gui_smoke.cjs");
