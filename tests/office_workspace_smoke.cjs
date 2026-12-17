"use strict";
// 測試共用功能區、簡報導覽及公式草稿。可選用正式 CLI 產生簡報頁面。
const assert=require("node:assert/strict");
const fs=require("node:fs");
const {execFileSync}=require("node:child_process");
const {chromium,webkit}=require("playwright");
const read=file=>fs.readFileSync(file,"utf8");
const titles=["夏季營運回顧","銷售與成長","下季工作重點","討論與提問"];
const cache=new Map();
async function check(browser,kind){
  const sheet=kind==="xlsx",deck=kind==="pptx",base=sheet?"apps/spreadsheet/":"apps/office/";
  const page=await browser.newPage({locale:"zh-TW",viewport:{width:1180,height:760}});
  const errors=[],requests=[];
  let savedFile;
  page.setDefaultTimeout(process.argv[2]?30000:5000);
  page.on("pageerror",e=>{console.error(e);errors.push(e.message);});
  await page.exposeFunction("bridge",raw=>{
    const [cmd,body="{}"]=raw.split("\n");
    if(cmd==="status") return JSON.stringify({pptx:true,docx:true});
    const q=JSON.parse(body),part=q.part||1;
    requests.push(q);
    if(sheet){
      const cells=Array.from({length:24},(_,r)=>Array.from({length:12},(_,c)=>{
        const input=[["銷售額","月份","區域"],["12600","四月","北區"],["15300","五月","中區"],["17800","六月","南區"]][r]?.[c]||"";
        return {input,display:input};
      }));
      return JSON.stringify({name:"夏季營運.xlsx",sheet:0,sheets:[{name:"銷售",state:"visible"}],row:1,column:1,cells});
    }
    if(deck && process.argv[2]){
      if(savedFile){
        return execFileSync(process.argv[2],["--office","read",savedFile,"--stdin"],{input:body,encoding:"utf8"});
      }
      const extras=process.env.OFFICE_BOX_PAGING ? Array.from({length:25},(_,i)=>({
        part:2,id:i+10,x:100000,y:100000+i*180000,w:2000000,h:180000,insert_text:"附註 "+(i+1)
      })):[];
      const input=JSON.stringify({...q,append:titles,slide_objects:[...extras,...(q.slide_objects||[])]});
      if((cmd==="save" || cmd==="update") && process.env.OFFICE_SAVE_DIR){
        savedFile=process.env.OFFICE_SAVE_DIR+"/layers-"+require("node:crypto").randomUUID()+".pptx";
        return execFileSync(process.argv[2],["--office","save","pptx",savedFile,"--stdin"],{input,encoding:"utf8"});
      }
      if(!cache.has(input)) cache.set(input,execFileSync(process.argv[2],["--office-ui","read","pptx","--stdin"],{input,encoding:"utf8"}));
      return cache.get(input);
    }
    if(q.slide_step) return JSON.stringify({format:kind,name:"夏季營運.pptx",part,parts:4,offset:0,revision:"r1",
      slide_order:["title_asc","reverse"].includes(q.slide_step.direction) && !q.slide_order?[1,4,3,2]:q.slide_step.direction==="up"?[2,1,4,3]:[1,2,3,4],
      blocks:[{id:"slide/"+part+"/1/1",editable:true,text:titles[part-1],marks:[]}]});
    return JSON.stringify({format:kind,name:"夏季營運."+kind,part,parts:deck?4:1,offset:0,revision:"r1",
      blocks:[{id:deck?"slide/"+part+"/1/1":"body/1",editable:true,text:titles[part-1],marks:[]}]});
  });
  await page.setContent(read(base+"index.html").replace("<body>",'<body data-office-format="'+kind+'">')
    .replace("/* AGENTIC_OFFICE_CHROME */",read("apps/office-suite/ribbon.css"))
    .replace("<!-- AGENTIC_OFFICE_FIND -->",read("apps/office-suite/find.html")));
  await page.addStyleTag({content:read("linux/webview/controls.css")});
  await page.evaluate(()=>window.webkit={messageHandlers:{documentEditor:{postMessage:raw=>window.bridge(raw)}}});
  for(const file of [base+(sheet?"sheet":"office")+".bundle.js","linux/webview/controls.js"]) await page.addScriptTag({content:read(file)});
  if(!sheet) await page.click("#open");
  await page.waitForSelector(sheet?"#rows td":"#text:not([readonly])");
  await page.click("#home-tab");
  await page.keyboard.press("Control+F1");
  assert(!await page.isVisible("#home-tools"));
  await page.click("#home-tab");
  assert(await page.isVisible("#home-tools"));
  await page.click("#office-search");
  await page.fill("#command-query","另存");
  assert(await page.locator("#command-results button").count()>0);
  await page.keyboard.press("Escape");
  await page.focus("#zoom-slider");
  await page.keyboard.press("ArrowRight");
  assert.equal(await page.textContent("#zoom-reset"),"110%");
  await page.click("#zoom-reset");
  if(deck){
    await page.click("#slide-list button[value='2']");
    await page.waitForSelector("#slide-list [value='2'][aria-current=true]");
    await page.click("#slide-outline");
    assert(await page.isVisible("#slide-list small"));
    await page.click("#slide-outline");
    await page.click("#view-tab");
    await page.click("#slide-sorter");
    assert(!await page.isVisible("#edit-panel"));
    await page.keyboard.press("Escape");
    await page.click("#home-tab");
    if(process.argv[2]) await page.waitForSelector("#slide-list button[value='3'] img",{timeout:15000});
  }
  if(deck && process.argv[2]){
    assert(await page.evaluate(()=>{
      const image=document.querySelector("#image").getBoundingClientRect();
      const panel=document.querySelector("#preview-panel").getBoundingClientRect();
      return image.width>0 && image.height>0 && image.top>=panel.top && image.bottom<=panel.bottom+1;
    }),"投影片必須完整落在畫布內");
    if(process.env.OFFICE_BOX_PAGING){
      const root=page.locator("#slide-objects button").last();
      await root.dblclick();
      await page.waitForFunction(()=>document.querySelector("#text").value==="附註 25",null,{timeout:15000});
      await page.click("#insert-tab");
      await page.click("#insert-box");
      await page.keyboard.press("Enter");
      await page.fill("#box-entry input","附註 26");
      await page.keyboard.press("Enter");
      await page.waitForFunction(()=>document.querySelector("#text").value==="附註 26",null,{timeout:15000});
      assert.deepEqual(errors,[]);
      console.log("跨 24 段的物件選取與插入通過");
      await page.close();
      return;
    }
    const shape=page.locator("#slide-objects button").first();
    const rect=await shape.boundingBox();
    assert(rect?.width>0 && rect.height>0);
    const drag=async(x,y,dx,dy)=>{
      await page.mouse.move(x,y);
      await page.mouse.down();
      await page.mouse.move(x+dx,y+dy,{steps:6});
      await page.mouse.up();
      await page.waitForSelector("#open:enabled",{state:"attached",timeout:20000});
    };
    await drag(rect.x+20,rect.y+20,24,12);
    await page.waitForSelector("#undo:enabled",{timeout:20000});
    const moved=await shape.boundingBox();
    assert(Math.abs(moved.x-rect.x-24)<1 && Math.abs(moved.y-rect.y-12)<1);
    await page.click("#undo");
    await page.waitForSelector("#redo:enabled",{timeout:20000});
    assert(Math.abs((await shape.boundingBox()).x-rect.x)<1);
    await page.click("#redo");
    await page.waitForSelector("#undo:enabled",{timeout:20000});
    await shape.focus();
    const handle=await shape.locator("span").boundingBox();
    await drag(handle.x+6,handle.y+6,-120,-75);
    const resized=await shape.boundingBox();
    assert(Math.abs(resized.width-rect.width+120)<1 && Math.abs(resized.height-rect.height+75)<1);
    assert(requests.some(q=>q.slide_objects?.[0].part===2));
    await page.click("#insert-tab");
    await page.click("#insert-box");
    await page.keyboard.press("Escape");
    assert.equal(await page.locator("#box-placement").count(),0);
    await page.click("#insert-box");
    const paper=await page.locator("#box-placement").boundingBox();
    await drag(paper.x+72,paper.y+92,312,72);
    const text="第二季年增 18%";
    await page.fill("#box-entry input",text);
    await page.keyboard.press("Enter");
    const second="#slide-objects button:nth-child(2)";
    await page.waitForSelector(second,{timeout:20000});
    assert.equal(await page.inputValue("#text"),text);
    const box=await page.locator(second).boundingBox();
    assert(Math.abs(box.width-312)<1 && Math.abs(box.height-72)<1);
    await page.click("#undo");
    await page.waitForSelector(second,{state:"detached",timeout:20000});
    await page.click("#redo");
    await page.waitForSelector(second,{timeout:20000});
    await drag(box.x+24,box.y+16,18,12);
    assert.equal(await page.locator("#slide-objects button").count(),2);
    assert(Math.abs((await page.locator(second).boundingBox()).x-box.x-18)<1);
    await page.locator(second).dblclick();
    assert.equal(await page.inputValue("#text"),text);
    await page.click("#insert-tab");
    assert.equal(await page.locator("#shape-gallery button").count(),7);
    await page.fill("#shape-fill","#208c8a");
    await page.click("#shape-rightArrow");
    const canvas=await page.locator("#box-placement").boundingBox();
    await drag(canvas.x+canvas.width*.45,canvas.y+canvas.height*.66,120,52);
    const arrow="#slide-objects button:nth-child(3)";
    await page.waitForSelector(arrow,{timeout:20000});
    assert(requests.some(q=>q.slide_objects?.some(s=>s.insert_shape==="rightArrow" && s.fill==="#208c8a")));
    assert(Math.abs((await page.locator(arrow).boundingBox()).width-120)<1);
    await page.click("#undo");
    await page.waitForSelector(arrow,{state:"detached",timeout:20000});
    await page.click("#redo");
    await page.waitForSelector(arrow,{timeout:20000});
    await page.click("#object-tab");
    const id=await page.getAttribute(arrow,"data-object");
    await page.selectOption("#object-picker",id);
    const align=async direction=>{
      await page.click("#object-"+direction);
      await page.waitForSelector("#object-apply:enabled",{timeout:20000});
      assert.equal(await page.inputValue("#object-picker"),id);
    };
    await align("center");
    await align("middle");
    const middle=await page.locator(arrow).boundingBox();
    const bounds=await page.locator("#slide-objects").boundingBox();
    assert(Math.abs(middle.x+middle.width/2-bounds.x-bounds.width/2)<1);
    assert(Math.abs(middle.y+middle.height/2-bounds.y-bounds.height/2)<1);
    await page.fill("#object-x","9999");
    await page.click("#object-apply");
    assert.equal((await page.locator(arrow).boundingBox()).x,middle.x);
    await page.fill("#object-x","5.25");
    await page.fill("#object-w","7.5");
    await page.click("#object-apply");
    await page.waitForSelector("#object-apply:enabled",{timeout:20000});
    assert(requests.some(q=>q.slide_objects?.some(s=>s.insert_shape==="rightArrow" && s.x===1890000 && s.w===2700000)));
    await page.click("#undo");
    await page.waitForSelector("#redo:enabled",{timeout:20000});
    assert(Math.abs((await page.locator(arrow).boundingBox()).x-middle.x)<1);
    await page.selectOption("#object-picker",id);
    const checkDepth=async(action,n)=>{
      await page.click("#"+action);
      await page.waitForSelector('#slide-objects button:nth-child('+n+')[data-object="'+id+'"]',{timeout:20000});
      assert.equal(await page.inputValue("#object-picker"),id);
    };
    assert(await page.isDisabled("#layer-front"));
    await checkDepth("layer-back",1);
    assert(await page.isDisabled("#layer-backward"));
    await checkDepth("layer-forward",2);
    await checkDepth("undo",1);
    await checkDepth("redo",2);
    await checkDepth("layer-front",3);
    await checkDepth("layer-backward",2);
    if(process.env.OFFICE_SAVE_DIR){
      await page.click("#quick-save");
      await page.waitForSelector("#undo:disabled",{timeout:30000});
      assert(savedFile);
      await page.waitForSelector('#slide-objects button:nth-child(2)[data-object="'+id+'"]');
      await page.selectOption("#object-picker",id);
      const {width,height,objects}=JSON.parse(execFileSync(process.argv[2],["--office","read",savedFile,"--stdin"],
        {input:JSON.stringify({part:2}),encoding:"utf8",timeout:30000})).slide_geometry;
      assert.equal(objects[1].id,Number(id));
      const saved=objects.find(o=>o.id===Number(id));
      assert(Math.abs(2*saved.x+saved.w-width)<=1 && Math.abs(2*saved.y+saved.h-height)<=1);
      console.log("投影片重新開啟後，水平與垂直中心誤差均小於 1 EMU");
    }
  }
  if(deck && !process.argv[2]){
    const thumb=n=>page.locator('#slide-list button[value="'+n+'"]');
    await page.click("#view-tab");
    await page.click("#slide-sorter");
    const chosen=()=>page.locator('#slide-list [aria-pressed=true]').evaluateAll(nodes=>nodes.map(b=>Number(b.value)));
    await page.click("#slide-multi");
    await thumb(4).click();
    assert(await page.isDisabled("#slide-step-reverse"));
    assert(await page.isDisabled("#slide-step-title_asc"));
    await thumb(2).click();
    for(const direction of ["title_asc","title_desc"]){
      await page.click("#slide-step-"+direction);
      await page.waitForSelector("#slide-step-"+direction+":enabled");
      const request=requests.findLast(q=>q.slide_step);
      assert.deepEqual(request.slide_step,{direction,pages:[2,4]});
      assert.equal(request.part,2);
      assert.deepEqual(await chosen(),[2,4]);
      if(direction==="title_desc") assert.deepEqual(request.slide_order,[1,4,3,2]);
      if(direction==="title_asc" && process.env.OFFICE_SORT_SCREEN)
        await page.screenshot({path:process.env.OFFICE_SORT_SCREEN});
    }
    await page.click("#slide-step-reverse");
    await page.waitForSelector("#slide-step-reverse:enabled");
    assert.deepEqual(requests.findLast(q=>q.slide_step).slide_step,{direction:"reverse",pages:[2,4]});
    assert.deepEqual(await chosen(),[2,4]);
    await page.click("#slide-step-reverse");
    await page.waitForSelector("#slide-step-reverse:enabled");
    assert.deepEqual(requests.findLast(q=>q.slide_step).slide_order,[1,4,3,2]);
    assert.deepEqual(await chosen(),[2,4]);
    await page.click("#slide-step-up");
    await page.waitForSelector("#slide-list [value='1'][aria-pressed=true]");
    assert.deepEqual(requests.findLast(q=>q.slide_step).slide_step,{direction:"up",pages:[2,4]});
    assert.deepEqual(await chosen(),[1,3]);
    await page.click("#slide-step-down");
    await page.waitForSelector("#slide-list [value='4'][aria-pressed=true]");
    assert.deepEqual(requests.findLast(q=>q.slide_step).slide_order,[2,1,4,3]);
    assert.deepEqual(await chosen(),[2,4]);
    await page.click("#slide-first");
    await page.waitForSelector("#slide-list [value='1'][aria-pressed=true]");
    assert.deepEqual(requests.findLast(q=>q.slide_order).slide_order,[2,4,1,3]);
    assert.deepEqual(await chosen(),[1,2]);
    assert(await page.isDisabled("#slide-step-up"));
    await page.click("#slide-last");
    await page.waitForSelector("#slide-list [value='4'][aria-pressed=true]");
    assert.deepEqual(requests.findLast(q=>q.slide_order).slide_order,[1,3,2,4]);
    assert(await page.isDisabled("#slide-step-down"));
    await thumb(3).dragTo(thumb(1));
    await page.waitForSelector("#slide-list [value='1'][aria-pressed=true]");
    assert.deepEqual(requests.findLast(q=>q.slide_order).slide_order,[2,4,1,3]);
    await page.click("#slide-clear");
    await thumb(2).click({modifiers:["ControlOrMeta"]});
    assert.deepEqual(await chosen(),[2]);
    await thumb(4).click({modifiers:["Shift"]});
    assert.deepEqual(await chosen(),[2,3,4]);
    await page.setViewportSize({width:375,height:650});
    assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
    await page.click("#slide-clear");
    await page.setViewportSize({width:1180,height:760});
    await page.keyboard.press("Escape");
    await page.click("#home-tab");
    await page.click("#reset-slides");
    await page.waitForSelector("#reset-slides:disabled");
    requests.length=0;
    await thumb(1).dragTo(thumb(3));
    await page.waitForSelector("#slide-list button[value='3'][aria-current=true]");
    assert.deepEqual(requests.find(q=>q.slide_order)?.slide_order,[2,3,1,4]);
    await page.click("#reset-slides");
    await page.waitForSelector("#reset-slides:disabled");
  }
  if(process.env.OFFICE_SCREENSHOTS) await page.screenshot({path:process.env.OFFICE_SCREENSHOTS+"/"+kind+".png"});
  assert.equal(await page.isVisible("#object-tab"),deck);
  if(sheet){
    assert.equal(await page.locator("#office-mark").textContent(),"X");
    await page.click('td[data-row="1"][data-column="0"]');
    await page.keyboard.press("Shift+ArrowDown");
    await page.keyboard.press("Shift+ArrowDown");
    await page.click("#formulas-tab");
    await page.click("#insert-sum");
    assert.equal(await page.inputValue("#input"),"=SUM(A2:A4)");
  }else{
    await page.click("#insert-tab");
    const before=await page.inputValue("#text");
    await page.click(deck?"#insert-number":"#insert-date");
    assert.notEqual(await page.inputValue("#text"),before);
    await page.click("#undo");
    assert.equal(await page.inputValue("#text"),before);
  }
  await page.setViewportSize({width:375,height:650});
  await page.click("#home-tab");
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  assert.deepEqual(errors,[]);
  console.log(kind,"功能區、指令搜尋、縮放與編輯通過");
  await page.close();
}
(async()=>{
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch(engine===webkit?{executablePath:process.env.OFFICE_WEBKIT_BIN}:{});
    try {for(const kind of process.env.OFFICE_BOX_PAGING||process.env.OFFICE_SLIDE_STEP?["pptx"]:["pptx","docx","xlsx"]) await check(browser,kind);}
    finally {await browser.close();}
  }
})().catch(e=>{console.error(e);process.exitCode=1;});
