"use strict";
// 模擬桌面橋接，驗證混合文字效果、繼承及特殊對齊的編輯邊界。
const assert=require("node:assert/strict");
const fs=require("node:fs");
const path=require("node:path");
const load=name=>fs.readFileSync(path.join(__dirname,"..",name),"utf8");
const html=load("apps/office/index.html").replace("/* AGENTIC_OFFICE_CHROME */",load("apps/office-suite/ribbon.css"))
  .replace("<!-- AGENTIC_OFFICE_FIND -->",load("apps/office-suite/find.html"));
async function check(browser,kind) {
  const page=await browser.newPage({locale:"zh-TW",viewport:{width:375,height:680}});
  page.setDefaultTimeout(5000);
  const errors=[];
  page.on("pageerror",e=>errors.push(e.message));
  try {
    await page.setContent(html.replace("<body>",'<body data-office-format="'+kind+'">'));
    await page.evaluate(format=>{
      const marks=["superscript","subscript"].map((baseline,start)=>({
        start,end:start+1,bold:true,italic:true,underline:true,strike:true,baseline
      }));
      const blocks=["center","inherit","unsupported","right"].map((alignment,id)=>({
        id:String(id),text:"甲😀",runLengths:[1,1],editable:id!==3,alignment,marks
      }));
      blocks.push({id:"4",text:"😀aßΟΣ尾",runLengths:[2,1,3],editable:true,marks:[
        {start:2,end:3,bold:true},{start:3,end:6,fontColor:"#123456"}
      ]});
      blocks.push({id:"5",text:"0😀a１- 中文Ｂ9",runLengths:[3,2,5],editable:true,marks:[{start:2,end:4,bold:true}]});
      const doc={revision:"test",name:"sample."+format,format,part:1,parts:1,offset:0,blocks};
      window.webkit={messageHandlers:{documentEditor:{postMessage:async cmd=>{
        if (cmd==="rich-read") return "R\n"+JSON.stringify({text:"貼",styles:"00",sizes:"06bd"});
        if (cmd==="status") return JSON.stringify({docx:true,pptx:true});
        if (cmd==="open" || cmd.startsWith("page\n")) return JSON.stringify(doc);
        if (cmd.startsWith("update\n")) window.edits=JSON.parse(cmd.slice(7)).edits;
        return "C";
      }}}};
    },kind);
    await page.addScriptTag({content:load("apps/office/office.bundle.js")});
    await page.click("#open");
    await page.click("#home-tab");
    for (const id of ["3","2","1","0"]) {
      await page.selectOption("#block",id);
      assert.equal(await page.isDisabled("#align-inherit"),id!=="0");
      assert.equal(await page.isDisabled("#align-left"),id==="2" || id==="3");
      assert.equal(await page.isDisabled("#clear-effects"),id==="3");
    }
    const select=async(a,b)=>page.$eval("#text",(e,[a,b])=>{e.focus();e.setSelectionRange(a,b);},[a,b]);
    const change=page.locator("#change-case");
    await page.selectOption("#block","3");
    await select(0,1);
    assert.ok(await change.isDisabled());
    assert.ok(await page.isDisabled("#fullwidth"));
    await page.selectOption("#block","5");
    await select(3,10);
    await page.click("#fullwidth");
    assert.equal(await page.inputValue("#text"),"0😀ａ１- 中文Ｂ9");
    await page.keyboard.press("Control+s");
    assert.deepEqual(await page.evaluate(()=>window.edits[0].runLengths),[3,2,5]);
    await select(3,10);
    await page.click("#halfwidth");
    assert.equal(await page.inputValue("#text"),"0😀a1- 中文B9");
    await page.keyboard.press("Control+z");
    assert.equal(await page.inputValue("#text"),"0😀ａ１- 中文Ｂ9");
    await page.keyboard.press("Control+z");
    assert.equal(await page.inputValue("#text"),"0😀a１- 中文Ｂ9");
    await page.selectOption("#block","4");
    await select(2,2);
    assert.ok(await change.isDisabled());
    await select(2,6);
    await change.click();
    const current=()=>page.inputValue("#text");
    assert.equal(await current(),"😀ASSΟΣ尾");
    assert.equal(await page.$eval("#text",e=>e.value.slice(e.selectionStart,e.selectionEnd)),"ASSΟΣ");
    await select(3,5);
    await page.waitForSelector('#bold[aria-pressed="true"]',{state:"attached"});
    await select(5,8);
    await page.waitForSelector('#font-color[data-color="#123456"]',{state:"attached"});
    await select(2,7);
    await page.keyboard.press("Shift+F3");
    assert.equal(await current(),"😀assος尾");
    await page.keyboard.press("Control+z");
    assert.equal(await current(),"😀ASSΟΣ尾");
    await page.keyboard.press("Control+s");
    const converted=await page.evaluate(()=>window.edits[0]);
    assert.deepEqual(converted.runLengths,[2,2,3]);
    await page.keyboard.press("Control+z");
    assert.equal(await current(),"😀aßΟΣ尾");
    await page.selectOption("#block","0");
    const active=()=>page.getAttribute("#format-painter","aria-pressed");
    const color=page.locator("#font-color");
    const rgb=()=>color.getAttribute("data-color");
    await select(1,3);
    await color.click();
    await page.click('#color-grid [title="#FFFFFF"]');
    assert.equal(await rgb(),"#FFFFFF");
    await page.keyboard.press("Control+s");
    assert.deepEqual(await page.evaluate(()=>window.edits[0].marks),[{start:1,end:2,fontColor:"#FFFFFF"}]);
    const marker=page.locator("#highlight");
    await marker.click();
    const palette=await page.locator("#color-grid button").evaluateAll(nodes=>nodes.map(node=>node.title));
    assert.equal(new Set(palette).size,16);
    await page.keyboard.press("Escape");
    for (const shade of palette) {
      await marker.click();
      await page.click('#color-grid [title="'+shade+'"]');
      assert.equal(await marker.getAttribute("data-color"),shade);
      assert.equal(await rgb(),"#FFFFFF");
      assert.ok(await page.locator("#styled-text span").last().evaluate(e=>!!e.style.backgroundColor));
      await page.keyboard.press("Control+s");
      assert.deepEqual(await page.evaluate(()=>window.edits[0].marks),[{start:1,end:2,fontColor:"#FFFFFF",highlight:shade}]);
      await page.keyboard.press("Control+z");
    }
    await marker.click();
    await page.click('#color-grid [title="#000000"]');
    await page.keyboard.press("Control+s");
    assert.deepEqual(await page.evaluate(()=>window.edits[0].marks),[{start:1,end:2,fontColor:"#FFFFFF",highlight:"#000000"}]);
    await select(0,3);
    await marker.click();
    assert.equal(await page.textContent("#color-status"),"混合顏色");
    await page.keyboard.press("Escape");
    await select(1,3);
    await marker.click();
    await page.click("#color-inherit");
    assert.equal(await marker.getAttribute("data-color"),"");
    assert.equal(await rgb(),"#FFFFFF");
    await page.keyboard.press("Control+z");
    assert.equal(await marker.getAttribute("data-color"),"#000000");
    await page.keyboard.press("Control+z");
    assert.equal(await marker.getAttribute("data-color"),"");
    await select(0,3);
    await color.click();
    assert.equal(await page.textContent("#color-status"),"混合顏色");
    await page.fill("#color-value","#zz9999");
    await page.click("#color-apply");
    assert.ok(await page.isVisible("#color-dialog"));
    await page.click("#color-cancel");
    await select(1,3);
    await color.click();
    assert.equal(await page.evaluate(()=>document.activeElement.title),"#FFFFFF");
    await page.click("#color-inherit");
    assert.equal(await rgb(),"");
    await page.keyboard.press("Control+z");
    assert.equal(await rgb(),"#FFFFFF");
    await page.keyboard.press("Control+z");
    assert.equal(await rgb(),"");
    const size=page.locator("#font-size");
    const changeSize=async pt=>{
      await size.fill(String(pt));
      await size.press("Enter");
    };
    await select(1,3);
    await changeSize(18.5);
    assert.equal(await size.inputValue(),"18.5");
    assert.deepEqual(await page.$eval("#text",e=>[e.selectionStart,e.selectionEnd]),[1,3]);
    await page.keyboard.press("Control+s");
    assert.deepEqual(await page.evaluate(()=>window.edits[0].marks),[{start:1,end:2,fontSize:18.5}]);
    await select(0,3);
    await page.waitForFunction(()=>document.getElementById("font-size").placeholder==="混合");
    await select(1,3);
    await page.click("#clear-effects");
    assert.equal(await size.inputValue(),"18.5");
    await page.keyboard.press("Control+z");
    await page.click("#reset-font-size");
    assert.equal(await size.inputValue(),"");
    await page.keyboard.press("Control+z");
    assert.equal(await size.inputValue(),"18.5");
    await page.keyboard.press("Control+z");
    assert.equal(await size.inputValue(),"");
    await select(0,3);
    await page.dblclick("#format-painter");
    assert.equal(await active(),"true");
    await page.selectOption("#block","3");
    await select(1,3);
    await page.keyboard.press("Enter");
    assert.equal(await active(),"true");
    await page.selectOption("#block","1");
    await select(1,3);
    await page.keyboard.press("Enter");
    assert.equal(await active(),"true");
    assert.equal(await page.getAttribute("#superscript","aria-pressed"),"true");
    await page.keyboard.press("Control+s");
    assert.deepEqual(await page.evaluate(()=>window.edits.map(e=>[e.id,e.marks])),[["1",[{start:1,end:2,baseline:"superscript"}]]]);
    await page.keyboard.press("Escape");
    assert.equal(await active(),"false");
    await page.keyboard.press("Control+z");
    await page.selectOption("#block","0");
    await select(1,3);
    await page.click("#format-painter");
    const field=page.locator("#text");
    await field.scrollIntoViewIfNeeded();
    const box=await field.boundingBox();
    const y=box.y+16;
    await page.mouse.move(box.x+12,y);
    await page.mouse.down();
    await page.mouse.move(box.x+box.width-12,y,{steps:8});
    await page.mouse.up();
    assert.deepEqual(await field.evaluate(e=>[e.selectionStart,e.selectionEnd]),[0,3]);
    assert.equal(await active(),"false");
    assert.equal(await page.getAttribute("#subscript","aria-pressed"),"true");
    await page.keyboard.press("Control+z");
    await page.focus("#text");
    await page.$eval("#text",el=>el.setSelectionRange(0,3));
    await page.click("#clear-effects");
    assert.equal(await page.getAttribute("#align-center","aria-pressed"),"true");
    assert.ok(await page.isDisabled("#clear-effects"));
    await page.keyboard.press("Control+s");
    const [edit]=await page.evaluate(()=>window.edits);
    assert.equal(edit.alignment,undefined);
    assert.equal(edit.text,"甲😀");
    for (const i of [0,1]) {
      const mark=edit.marks.find(m=>m.start<=i && i<m.end);
      for (const key of ["bold","italic","underline","strike"]) assert.equal(mark[key],false);
      assert.equal(mark.baseline,"normal");
    }
    await page.keyboard.press("Control+z");
    await page.$eval("#text",el=>{el.focus();el.setSelectionRange(0,0);});
    await page.click("#clear-effects");
    await page.keyboard.insertText("乙");
    await page.keyboard.press("Control+s");
    const [insert]=await page.evaluate(()=>window.edits);
    assert.equal(insert.text,"乙甲😀");
    assert.deepEqual(insert.marks,[{start:0,end:1,bold:false,italic:false,underline:false,strike:false,baseline:"normal"}]);
    await select(0,1);
    await page.click("#format-painter",{modifiers:["Shift"]});
    await select(1,4);
    await page.keyboard.press("Enter");
    assert.equal(await active(),"true");
    assert.ok(await page.isDisabled("#clear-effects"));
    await page.click("#file-tab");
    await page.click("#open");
    await page.click("#discard");
    await page.waitForFunction(()=>document.querySelector("#text").value==="甲😀" && !document.querySelector("#open").disabled);
    assert.equal(await active(),"false");
    assert.equal(await page.inputValue("#text"),"甲😀");
    await page.click("#home-tab");
    await select(1,1);
    await changeSize(401);
    assert.equal(await size.evaluate(e=>e.validity.rangeOverflow),true);
    await size.press("Escape");
    assert.equal(await size.inputValue(),"");
    await color.click();
    await page.click('#color-grid [title="#000000"]');
    await marker.click();
    await page.click('#color-grid [title="#FFFFFF"]');
    await changeSize(22);
    await page.keyboard.insertText("字");
    await page.keyboard.press("Control+s");
    const [typed]=await page.evaluate(()=>window.edits);
    assert.equal(typed.text,"甲字😀");
    assert.equal(typed.marks.find(m=>m.start===1 && m.end===2).highlight,"#FFFFFF");
    assert.equal(typed.marks.find(m=>m.start===1 && m.end===2).fontColor,"#000000");
    assert.equal(typed.marks.find(m=>m.start===1 && m.end===2).fontSize,22);
    assert.ok(typed.marks.every(m=>!m.fontSize || m.start===1 && m.end===2));
    await select(0,1);
    await page.keyboard.press("Control+v");
    await page.waitForFunction(()=>document.querySelector("#text").value==="貼字😀");
    await select(0,1);
    await page.waitForFunction(value=>document.querySelector("#font-size").value===value,kind==="docx"?"17.5":"17.25");
    await page.keyboard.press("Control+s");
    const [paste]=await page.evaluate(()=>window.edits);
    assert.equal(paste.marks.find(m=>m.start===0).fontSize,kind==="docx"?17.5:17.25);
    assert.deepEqual(errors,[]);
    console.log(kind+" 大小寫、螢光筆、顏色、字級輸入、格式刷拖曳、混合文字效果、游標輸入、唯讀及特殊對齊通過");
  } finally {await page.close();}
}
(async()=>{
  for (const engine of ["chromium","webkit"]) {
    const browser=await require("playwright")[engine].launch(engine==="webkit" ?
      {executablePath:process.env.OFFICE_WEBKIT_PATH} : {});
    try {for (const kind of ["docx","pptx"]) await check(browser,kind);}
    finally {await browser.close();}
  }
})().catch(e=>{console.error(e);process.exitCode=1;});
