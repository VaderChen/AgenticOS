"use strict";
// 使用正式編輯器封裝，記錄桌面橋接訊息。
const {chromium}=require("playwright-core");
const assert=require("node:assert/strict");
const read=file=>require("node:fs").readFileSync(__dirname+"/../apps/"+file,"utf8");
(async()=>{
  const browser=await chromium.launch({executablePath:process.env.CHROME_BIN});
  try {
    const page=await browser.newPage({locale:"zh-TW",viewport:{width:760,height:640}});
    page.setDefaultTimeout(4000);
    const requests=[],errors=[];
    page.on("pageerror",e=>errors.push(e.message));
    await page.exposeFunction("bridge",raw=>{
      const [cmd,body]=raw.split("\n");
      if(cmd==="status") return JSON.stringify({docx:true,pptx:true});
      const request=JSON.parse(body||"{}"),part=request.part||1;
      requests.push({cmd,...request});
      if(cmd==="update") return JSON.stringify({saved:true,revision:"r2",name:"sample.pptx",directory_synced:true});
      return JSON.stringify({format:"pptx",name:"sample.pptx",revision:request.revision||"r1",part,parts:3,
        slide_order:request.slide_sort ? (request.slide_sort.descending ? [2,3,1] : [1,3,2]) : undefined,
        offset:0,blocks:[{id:"slide/"+part+"/1/1",editable:true,text:"頁面",marks:[]}]});
    });
    await page.setContent(read("office/index.html")
      .replace("/* AGENTIC_OFFICE_CHROME */",read("office-suite/ribbon.css"))
      .replace("<!-- AGENTIC_OFFICE_FIND -->",read("office-suite/find.html"))
      .replace("<body>",'<body data-office-format="pptx">'));
    await page.evaluate(()=>{window.webkit={messageHandlers:{documentEditor:{postMessage:v=>window.bridge(v)}}};});
    await page.addScriptTag({content:read("office/office.bundle.js")});
    await page.evaluate(()=>document.querySelector("#open").click());
    await page.waitForSelector("#move-slide:enabled");
    assert(await page.isDisabled("#reverse-slides"));
    assert(await page.isDisabled("#reset-slides"));
    assert(await page.isDisabled("#slide-title-asc"));
    await page.fill("#slide-count","3");
    await page.click("#slide-title-asc");
    await page.waitForSelector("#reset-slides:enabled");
    assert.deepEqual(requests.at(-1).slide_sort,{start:1,count:3,descending:false});
    assert(requests.at(-1).preview);
    await page.click("#slide-title-desc");
    await page.waitForSelector("#move-slide:enabled");
    assert.deepEqual(requests.at(-1).slide_order,[1,3,2]);
    assert(requests.at(-1).slide_sort.descending);
    await page.click("#reset-slides");
    await page.waitForSelector("#reset-slides:disabled");
    await page.fill("#slide-count","4");
    assert(await page.isDisabled("#reverse-slides"));
    await page.fill("#slide-count","3");
    await page.click("#reverse-slides");
    await page.waitForSelector("#reset-slides:enabled");
    assert.deepEqual(requests.at(-1).slide_order,[3,2,1]);
    assert(requests.at(-1).preview);
    await page.fill("#slide-count","2");
    await page.click("#reverse-slides");
    await page.waitForSelector("#reset-slides:enabled");
    assert.deepEqual(requests.at(-1).slide_order,[2,3,1]);
    await page.click("#reset-slides");
    await page.waitForSelector("#move-slide:enabled");
    assert.deepEqual(requests.at(-1).slide_order,[1,2,3]);
    assert(await page.isDisabled("#reset-slides"));
    await page.fill("#slide-count","2");
    await page.fill("#slide-target","3");
    const before=requests.length;
    await page.click("#move-slide");
    assert.equal(requests.length,before);
    assert.match(await page.textContent("#state"),/目的頁上限 2/);
    await page.fill("#slide-target","2");
    await page.click("#move-slide");
    await page.waitForFunction(()=>document.querySelector("#slide-number").textContent==="2 / 3");
    assert.deepEqual(requests.at(-1).slide_order,[3,1,2]);
    assert.equal(await page.inputValue("#slide-count"),"1");
    await page.fill("#slide-count","2");
    await page.fill("#slide-target","1");
    await page.click("#move-slide");
    await page.waitForFunction(()=>document.querySelector("#slide-number").textContent==="1 / 3");
    assert.deepEqual(requests.at(-1).slide_order,[1,2,3]);
    for(const [part,order] of [[3,[2,3,1]],[2,[2,1,3]]]){
      await page.fill("#slide-target",String(part));
      await page.click("#move-slide");
      await page.waitForFunction(n=>document.querySelector("#slide-number").textContent===n+" / 3",part);
      assert.deepEqual(requests.at(-1).slide_order,order);
    }
    await page.fill("#slide-count","2");
    await page.click("#reverse-slides");
    await page.waitForSelector("#move-slide:enabled");
    assert.deepEqual(requests.at(-1).slide_order,[2,3,1]);
    await page.evaluate(()=>document.querySelector("#update").click());
    await page.waitForSelector("#move-slide:enabled");
    assert.equal(requests.at(-1).cmd,"update");
    assert.deepEqual(requests.at(-1).slide_order,[2,3,1]);
    assert(await page.isDisabled("#reset-slides"));
    await page.click("#next-slide");
    assert.equal(requests.at(-1).slide_order,undefined);
    assert.equal(requests.at(-1).revision,"r2");
    await page.fill("#text","尚未儲存");
    await page.fill("#slide-target","1");
    const count=requests.length;
    await page.click("#move-slide");
    assert.equal(requests.length,count);
    assert.match(await page.textContent("#state"),/請先儲存/);
    assert.deepEqual(errors,[]);
    console.log("標題升降冪、反轉、還原順序、移動、連續排序、儲存、草稿保護通過");
  } finally {await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
