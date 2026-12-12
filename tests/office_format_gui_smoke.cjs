"use strict";
// 以正式 CLI 與共用 WebView 介面編輯 DOCX、PPTX。工作目錄須可由兩者讀寫。
// node tests/office_format_gui_smoke.cjs /路徑/agenticos /可寫暫存目錄 [含 source.docx、source.pptx 的唯讀樣本目錄]
const assert=require("node:assert/strict");
const {execFile}=require("node:child_process");
const fs=require("node:fs/promises");
const path=require("node:path");
const {createHash}=require("node:crypto");
const {chromium,webkit}=require("playwright");
const [binary,root,fixtures]=process.argv.slice(2);
assert.ok(binary && root,"請提供 CLI 與測試暫存目錄");
const load=name=>fs.readFile(path.join(__dirname,"..",name),"utf8");
const labels={"zh-TW":["粗體","斜體","底線"],en:["Bold","Italic","Underline"],ja:["太字","斜体","下線"],ko:["굵게","기울임꼴","밑줄"]};
const baselineNames={"zh-TW":["上標","下標"],en:["Superscript","Subscript"],ja:["上付き文字","下付き文字"],ko:["위 첨자","아래 첨자"]};
const strikeNames={"zh-TW":"刪除線",en:"Strikethrough",ja:"取り消し線",ko:"취소선"};
const sample="甲😀乙丙A", baseline=[{start:1,end:2,bold:true}];

function office(action,args,body) {
  return new Promise((resolve,reject)=>{
    const child=execFile(binary,["--office-ui",action,...args,...(body?["--stdin"]:[])],{timeout:90000,maxBuffer:6*1024*1024},(err,stdout)=>{
      if (err) { reject(err); return; }
      try { resolve(JSON.parse(stdout)); } catch (bad) { reject(bad); }
    });
    child.stdin.end(body ? JSON.stringify(body) : "");
  });
}
function styleAt(marks,i,key) {
  return (marks||[]).reduce((value,mark)=>mark.start<=i && i<mark.end && key in mark ? mark[key] : value,false);
}
// 每種語言共用剪貼簿，下一個編輯器取得上個編輯器的真實複製結果。
const transfers=new Map();
async function run(browser,folder,kind,locale) {
  const input=path.join(folder,"original."+kind), dest=path.join(folder,"output."+kind);
  let source=kind, sourceHash;
  const digest=async file=>createHash("sha256").update(await fs.readFile(file)).digest("hex");
  if (fixtures) {
    const fixture=path.join(fixtures,"source."+kind);
    sourceHash=await digest(fixture);
    source=path.join(folder,"sample."+kind);
    await fs.copyFile(fixture,source);
    await fs.chmod(source,0o444);
  }
  const start=await office("read",[source]);
  const first=start.blocks.find(item=>item.editable);
  assert.ok(first,"測試樣本需要一個可編輯的文字區塊");
  const seeded=await office("save",[source,input],{revision:start.revision,edits:[{part:start.part,id:first.id,before:first.text,text:sample,
    marks:[{start:0,end:Array.from(sample).length,bold:false,italic:false,underline:false,strike:false},...baseline]}]});
  assert.ok(seeded.saved,seeded.error);
  const firstBlock=async file=>(await office("read",[file])).blocks.find(block=>block.id===first.id);
  const snapshot=await firstBlock(input);
  assert.ok(styleAt(snapshot.marks,1,"bold"),"引擎須回傳原始粗體");
  const page=await browser.newPage({locale,viewport:{width:375,height:680}});
  const errors=[],writes=[];
  let current=input,cancelSave=false,packet=null,plain="",rejectCopy=false;
  const pasted=path.join(folder,"pasted."+kind);
  page.setDefaultTimeout(65000);
  page.on("pageerror",e=>errors.push(e.message));
  const ready=()=>page.waitForFunction(()=>!document.querySelector("#open").disabled);
  const select=async (a,b)=>page.$eval("#text",(field,[a,b])=>{
    field.focus();field.setSelectionRange(a,b);field.dispatchEvent(new Event("select"));
  },[a,b]);
  const press=async key=>{await page.keyboard.press(key);await ready();};
  const state=id=>page.getAttribute("#"+id,"aria-pressed");
  const bodyText=()=>page.inputValue("#text");
  const value=target=>page.waitForFunction(t=>document.querySelector("#text").value===t,target);
  try {
    await page.exposeFunction("hostOffice",async raw=>{
      if (raw.startsWith("rich-") || raw==="paste") {
        await new Promise(resolve=>setTimeout(resolve,30));
        if (raw==="paste") return "P\n"+plain;
        if (raw==="rich-read") return packet ? "R\n"+packet : "P\n"+plain;
        if (rejectCopy) return "E";
        assert.ok(raw.startsWith("rich-store\n"));
        const value=raw.slice(11), end=value.indexOf("\n");
        packet=value.slice(0,end); plain=value.slice(end+1);
        return "OK";
      }
      const at=raw.indexOf("\n"), action=at<0?raw:raw.slice(0,at), body=at<0?undefined:JSON.parse(raw.slice(at+1));
      let result;
      if (action==="status") result={docx:true,pptx:true};
      else if (action==="open" || action==="page") {
        if (action==="open") current=input;
        result=await office("read",[current],body);
      } else if (action==="save" || action==="update") {
        if (action==="save" && cancelSave) {cancelSave=false;return "C";}
        const target=writes.some(w=>w.result.saved) ? pasted : dest;
        result=await office(action,action==="save"?[current,target]:[current],body);
        writes.push({result,body});
        if (result.saved && action==="save") current=target;
      } else throw Error("非預期指令 "+action);
      return JSON.stringify(result);
    });
    const html=(await load("apps/office/index.html")).replace("/* AGENTIC_OFFICE_CHROME */",await load("apps/office-suite/ribbon.css"))
      .replace("<!-- AGENTIC_OFFICE_FIND -->",await load("apps/office-suite/find.html")).replace("<body>",'<body data-office-format="'+kind+'">');
    await page.setContent(html);
    await page.addStyleTag({content:await load("linux/webview/controls.css")});
    await page.evaluate(()=>{window.webkit={messageHandlers:{documentEditor:{postMessage:v=>window.hostOffice(v)}}};});
    for (const script of ["apps/office/office.bundle.js","linux/webview/controls.js"]) await page.addScriptTag({content:await load(script)});
    await ready(); await page.click("#open"); await page.waitForFunction(()=>document.querySelector("#title").textContent.startsWith("original.")); await ready();
    const selectSample=async()=>{
      const index=start.blocks.findIndex(block=>block.id===first.id);
      if (await page.inputValue("#block")!==String(index)) await page.selectOption("#block",String(index));
      await value(sample);
      await ready();
    };
    await selectSample();
    await page.click("#home-tab");
    for (const [i,key] of ["bold","italic","underline","strike","superscript","subscript"].entries()) {
      const button=page.getByRole("button",{name:[...labels[locale],strikeNames[locale],...baselineNames[locale]][i],exact:true});
      assert.equal(await button.getAttribute("id"),key);
      assert.ok(await button.evaluate(node=>node.classList.contains("aos-icon-action") &&
        getComputedStyle(node,"::before").maskImage.includes("image/svg+xml")));
      const bounds=await button.boundingBox();
      assert.ok(bounds && bounds.x>=0 && bounds.x+bounds.width<=375);
    }
    const brush=page.locator("#format-painter");
    assert.equal(await brush.textContent(),({"zh-TW":"格式刷",en:"Format Painter",ja:"書式のコピー",ko:"서식 복사"})[locale]);
    assert.ok(await brush.evaluate(el=>el.classList.contains("aos-icon-action") && el.getBoundingClientRect().right<=innerWidth));
    await select(1,4);
    assert.equal(await state("bold"),"mixed");
    await page.click("#bold");
    assert.equal(await state("bold"),"true");
    assert.deepEqual(await page.$eval("#text",e=>[e.selectionStart,e.selectionEnd,e===document.activeElement]),[1,4,true]);
    await press("Control+i");
    assert.equal(await state("italic"),"true");
    assert.equal(await page.textContent("#styled-text"),sample);
    assert.equal(await page.locator("#styled-text span").evaluateAll(s=>s.filter(n=>n.style.fontStyle==="italic").map(n=>n.textContent).join("")),"😀乙");
    await press("Control+z");assert.equal(await state("italic"),"false");
    await press("Control+z");assert.equal(await state("bold"),"mixed");
    await press("Control+y");await press("Control+y");
    await select(1,4);await page.click("#underline");
    assert.equal(await state("underline"),"true");
    assert.equal(await page.locator("#styled-text span").evaluateAll(s=>s.filter(n=>n.style.textDecoration.includes("underline")).map(n=>n.textContent).join("")),"😀乙");
    await press("Control+z");assert.equal(await state("underline"),"false");
    await press("Control+y");assert.equal(await state("underline"),"true");
    await select(1,4);await page.click("#superscript");
    assert.equal(await state("superscript"),"true");
    await press("Control+=");assert.equal(await state("subscript"),"true");
    assert.equal(await state("superscript"),"false");
    await press("Control+=");assert.equal(await state("subscript"),"false");
    await page.click("#strike");assert.equal(await state("strike"),"true");
    assert.equal(await page.locator("#styled-text span").evaluateAll(spans=>spans.filter(n=>
      n.style.textDecoration.includes("underline") && n.style.textDecoration.includes("line-through")
    ).map(n=>n.textContent).join("")),"😀乙");
    await select(0,4);assert.equal(await state("strike"),"mixed");
    await select(1,4);await press("Control+5");assert.equal(await state("strike"),"false");
    await press("Control+z");assert.equal(await state("strike"),"true");
    await select(1,4);
    await page.click("#align-center");
    assert.equal(await state("align-center"),"true");
    assert.deepEqual(await page.$eval("#text",e=>[e.selectionStart,e.selectionEnd,e.style.textAlign]),[1,4,"center"]);
    for (const [key,mode] of [["l","left"],["r","right"],["j","justify"],["e","center"]]) {
      await press("Control+"+key);
      assert.equal(await state("align-"+mode),"true");
      assert.ok(await page.locator("#align-"+mode).evaluate(el=>el.classList.contains("aos-icon-action") && el.getBoundingClientRect().right<=innerWidth));
    }
    await press("Control+z");assert.equal(await state("align-justify"),"true");
    await press("Control+y");assert.equal(await state("align-center"),"true");
    await page.click("#file-tab");cancelSave=true;await page.click("#save");await ready();
    assert.equal(writes.length,0);
    assert.ok((await page.textContent("#title")).includes("•"));
    await page.click("#save");await ready();
    assert.ok(writes.at(-1).result.saved,writes.at(-1).result.error);
    let reloaded=await firstBlock(dest);
    assert.equal(reloaded.alignment,"center");
    for (const key of ["bold","italic","underline","strike"])
      assert.deepEqual(Array.from(sample,(_,i)=>styleAt(reloaded.marks,i,key)),[false,true,true,false,false]);
    await select(1,4);await press("Meta+r");await press("Meta+5");assert.equal(await state("strike"),"false");
    await press("Meta+i");await press("Meta+u");
    await press("Control+s");assert.ok(writes.at(-1).result.saved);
    reloaded=await firstBlock(dest);
    assert.equal(reloaded.alignment,"right");
    assert.equal(styleAt(reloaded.marks,2,"strike"),false);
    assert.equal(styleAt(reloaded.marks,2,"italic"),false);
    assert.equal(styleAt(reloaded.marks,2,"underline"),false);
    await page.click("#home-tab");
    for (const id of ["clear-effects","align-inherit"]) {
      assert.ok(await page.locator("#"+id).evaluate(el=>el.classList.contains("aos-icon-action") &&
        el.getBoundingClientRect().right<=innerWidth && el.textContent.trim().length>0));
    }
    await select(1,4);
    await page.click("#align-inherit");
    assert.ok(await page.isDisabled("#align-inherit"));
    assert.equal(await state("bold"),"true");
    assert.deepEqual(await page.$eval("#text",e=>[e.selectionStart,e.selectionEnd,e.style.textAlign]),[1,4,""]);
    await press("Control+z");assert.equal(await state("align-right"),"true");
    await press("Control+y");assert.ok(await page.isDisabled("#align-inherit"));
    await press("Control+s");assert.ok(writes.at(-1).result.saved);
    reloaded=await firstBlock(dest);
    assert.equal(reloaded.alignment,"inherit");
    assert.ok(styleAt(reloaded.marks,2,"bold"));
    await select(1,3);
    await page.click("#superscript");
    await page.click("#clear-effects");
    assert.equal(await state("superscript"),"false");
    assert.equal(await state("bold"),"false");
    assert.ok(await page.isDisabled("#clear-effects"));
    await select(3,4);assert.equal(await state("bold"),"true");
    await press("Control+z");assert.equal(await state("superscript"),"true");
    await press("Control+y");assert.equal(await state("bold"),"false");
    await press("Control+s");assert.ok(writes.at(-1).result.saved);
    reloaded=await firstBlock(dest);
    assert.equal(reloaded.alignment,"inherit");
    assert.deepEqual(Array.from(sample,(_,i)=>styleAt(reloaded.marks,i,"bold")),[false,false,true,false,false]);
    await select(sample.length,sample.length);
    await press("Control+i");
    await page.click("#clear-effects");
    assert.equal(await state("italic"),"false");
    await press("Control+i");await press("Control+u");await page.keyboard.insertText("💼");await page.click("#apply");
    await page.click("#home-tab");
    await select(3,4);
    assert.equal(await state("bold"),"true");
    const size=page.locator("#font-size");
    const points=kind==="docx" ? 17.5 : 17.25;
    assert.ok(await size.evaluate(e=>e.getBoundingClientRect().right<=innerWidth));
    await size.fill(String(points));await size.press("Enter");
    assert.equal(await size.inputValue(),String(points));
    const color=page.locator("#font-color");
    const swatch=()=>page.click('#color-grid [title="#2563EB"]');
    await color.click();
    assert.equal(await page.textContent("#color-heading"),({"zh-TW":"文字顏色",en:"Font Color",ja:"文字の色",ko:"글꼴 색"})[locale]);
    assert.ok(await page.locator("#color-dialog").evaluate(d=>d.getBoundingClientRect().right<=innerWidth && d.scrollWidth<=d.clientWidth));
    await swatch();
    assert.equal(await color.getAttribute("data-color"),"#2563EB");
    const marker=page.locator("#highlight");
    await marker.click();
    assert.equal(await page.textContent("#color-heading"),({"zh-TW":"螢光筆",en:"Text Highlight Color",ja:"蛍光ペン",ko:"텍스트 강조 색"})[locale]);
    assert.equal(await page.locator("#color-grid button").count(),16);
    assert.ok(await page.isHidden("#color-value"));
    await page.click('#color-grid [title="#FFFF00"]');
    assert.equal(await marker.getAttribute("data-color"),"#FFFF00");
    assert.equal(await color.getAttribute("data-color"),"#2563EB");
    await brush.click();
    assert.equal(await state("format-painter"),"true");
    await page.click(kind==="docx"?"#append-paragraph":"#append-slide");await value("");await ready();
    await page.fill("#text","新頁🎵");await select(2,4);await press("Enter");
    assert.equal(await state("format-painter"),"false");
    assert.equal(await state("bold"),"true");
    assert.equal(await bodyText(),"新頁🎵");
    await press("Control+s");assert.ok(writes.at(-1).result.saved,writes.at(-1).result.error);
    reloaded=await firstBlock(dest);
    assert.equal(reloaded.text,sample+"💼");
    assert.ok(styleAt(reloaded.marks,5,"underline"));
    assert.ok(styleAt(reloaded.marks,5,"italic"),"插入游標的粗斜體套用在新文字");
    const last=(await office("read",[dest],{select_last:true})).blocks[0];
    assert.equal(styleAt(reloaded.marks,2,"fontSize"),points);
    assert.equal(styleAt(last.marks,2,"fontSize"),points);
    assert.equal(styleAt(reloaded.marks,2,"fontColor"),"#2563EB");
    assert.equal(styleAt(last.marks,2,"fontColor"),"#2563EB");
    for (const block of [last,reloaded]) assert.equal(styleAt(block.marks,2,"highlight"),"#FFFF00");
    assert.equal(last.text,"新頁🎵");assert.ok(styleAt(last.marks,2,"bold"));
    await press("Control+z");await select(2,4);assert.equal(await state("bold"),"false");
    await press("Control+y");await select(2,4);assert.equal(await state("bold"),"true");
    await press("Control+i");await page.click("#file-tab");await page.click("#open");await page.click("#cancel");
    assert.equal(await bodyText(),"新頁🎵");
    await page.click("#open");await page.click("#discard");await ready();await selectSample();
    await select(1,4);assert.equal(await state("italic"),"false");
    await press("Control+i");assert.equal(await state("italic"),"true");
    await press("Control+u");assert.equal(await state("underline"),"true");
    await press("Control+5");assert.equal(await state("strike"),"true");
    await select(1,3);await press("Control+Shift+=");assert.equal(await state("superscript"),"true");
    await select(3,4);await press("Control+=");assert.equal(await state("subscript"),"true");
    await select(0,4);await page.click("#home-tab");
    await color.click();
    await page.fill("#color-value","#aabbcc");
    await page.click("#color-apply");
    await marker.click();
    await page.click('#color-grid [title="#00FFFF"]');
    await size.fill("21.5");await size.press("Enter");
    await select(0,4);await press("Control+c");
    assert.equal(plain,"甲😀乙");
    assert.deepEqual(JSON.parse(packet),{text:plain,styles:"001f2e",sizes:"086608660866",colors:"0aabbcd".repeat(3),markers:"030303"});
    const previous=transfers.get(locale);
    transfers.set(locale,{packet,plain,kind});
    if (previous) {
      assert.notEqual(previous.kind,kind);
      ({packet,plain}=previous);
    }
    await select(1,4);await press("Control+i");
    await select(0,4);await press("Control+v");
    assert.equal(await bodyText(),sample);
    await select(1,3);assert.equal(await state("italic"),"true");
    await press("Control+z");await select(1,3);assert.equal(await state("italic"),"false");
    await press("Control+y");
    await select(sample.length,sample.length);await press("Control+Shift+v");
    assert.equal(await bodyText(),sample+plain);
    await select(sample.length,sample.length+4);assert.equal(await state("underline"),"false");
    await press("Control+z");assert.equal(await bodyText(),sample);
    await select(sample.length,sample.length);await press("Control+v");
    assert.equal(await bodyText(),sample+plain);
    await select(sample.length,sample.length+4);rejectCopy=true;await press("Control+x");
    assert.equal(await bodyText(),sample+plain);
    rejectCopy=false;await press("Control+x");assert.equal(await bodyText(),sample);
    await press("Control+z");assert.equal(await bodyText(),sample+plain);
    await page.click("#file-tab");await page.click("#save");await ready();
    assert.ok(writes.at(-1).result.saved,writes.at(-1).result.error);
    const restored=await firstBlock(pasted);
    assert.equal(restored.text,sample+plain);
    for (const i of [0,1,2,5,6,7]) assert.equal(styleAt(restored.marks,i,"highlight"),"#00FFFF");
    for (const i of [0,1,2,5,6,7]) assert.equal(styleAt(restored.marks,i,"fontColor"),"#AABBCC");
    for (const i of [0,1,2,5,6,7]) assert.equal(styleAt(restored.marks,i,"fontSize"),21.5);
    assert.deepEqual(Array.from(restored.text,(_,i)=>restored.marks.find(m=>m.start<=i && i<m.end)?.baseline || "normal"),
      ["normal","superscript","subscript","normal","normal","normal","superscript","subscript"]);
    for (const [key,expected] of Object.entries({bold:[false,true,false],italic:[false,true,true],underline:[false,true,true],strike:[false,true,true]})) {
      assert.deepEqual([5,6,7].map(i=>styleAt(restored.marks,i,key)),expected);
    }
    await select(0,1);packet='{"styles":"zz","text":"失敗"}';await press("Control+v");
    assert.equal(await bodyText(),restored.text);
    packet=null;plain="過".repeat(3000);await press("Control+v");
    assert.equal(await bodyText(),restored.text);
    await page.focus("#text");
    await page.keyboard.press("Control+h");
    await page.waitForFunction(()=>document.querySelector("#replace-tools").open && document.querySelector("#office-find").open);
    await page.fill("#replacement","新🎵");
    await page.fill("#find-query","乙");
    await page.press("#find-query","Enter");
    await page.waitForFunction(()=>!document.querySelector("#find-submit").disabled && document.querySelector("#find-status").textContent);
    assert.equal(await page.locator("#find-results li").count(),2);
    const action=page.locator("#find-results li").nth(1).locator("button").nth(1);
    assert.equal(await action.textContent(),({"zh-TW":"取代",en:"Replace",ja:"置換",ko:"바꾸기"})[locale]);
    assert.ok(await page.locator("#office-find").evaluate(el=>el.scrollWidth<=el.clientWidth));
    await action.click();
    const changed=sample+"甲😀新🎵";
    await value(changed);
    await press("Control+z");await value(restored.text);
    await press("Control+y");await value(changed);
    await page.click("#update");await ready();
    assert.ok(writes.at(-1).result.saved);
    const replaced=await firstBlock(pasted);
    assert.equal(replaced.text,changed);
    for (const i of [7,8]) {
      assert.equal(styleAt(replaced.marks,i,"baseline"),"subscript");
      assert.ok(styleAt(replaced.marks,i,"italic"));
    }
    await page.focus("#text");await press("Control+h");
    await page.fill("#find-query","😀");await page.fill("#replacement","🎼音");
    await page.click("#replace-all");
    const all=changed.replaceAll("😀","🎼音");
    await value(all);await ready();
    await press("Control+z");await value(changed);
    await press("Control+y");await value(all);
    await page.click("#update");await ready();
    assert.ok(writes.at(-1).result.saved);
    const bulk=await firstBlock(pasted);
    assert.equal(bulk.text,all);
    for (const i of [1,2,7,8]) {
      assert.equal(styleAt(bulk.marks,i,"baseline"),"superscript");
      assert.ok(styleAt(bulk.marks,i,"bold"));
    }
    await press("Control+z");await value(changed);
    await press("Control+y");await value(all);
    assert.deepEqual(await firstBlock(input),snapshot);
    if (fixtures) assert.equal(await digest(path.join(fixtures,"source."+kind)),sourceHash);
    assert.deepEqual(errors,[]);
    console.log(kind+" "+locale+" 螢光筆、文字顏色、字級、格式刷、段落對齊、選區、刪除線與底線、混合格式、格式剪貼、純文字貼上、游標輸入、歷程、重新開啟、另存、逐筆及全部取代與新增段落格式通過");
  } finally {await page.close();}
}
(async()=>{
  const browser=await (process.env.OFFICE_TEST_BROWSER==="webkit"?webkit:chromium).launch();
  try {
    for (const kind of (process.env.OFFICE_TEST_FORMAT || "docx,pptx").split(","))
      for (const locale of (process.env.OFFICE_TEST_LOCALES || "zh-TW").split(",")) {
        const folder=await fs.mkdtemp(path.join(path.resolve(root),"format-"));
        try {await run(browser,folder,kind,locale);} finally {await fs.rm(folder,{recursive:true,force:true});}
      }
  } finally {await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
