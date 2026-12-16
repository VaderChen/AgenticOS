"use strict";
// 使用正式編輯器封裝，記錄桌面橋接訊息。
const {chromium,webkit}=require("playwright-core");
const assert=require("node:assert/strict");
const read=file=>require("node:fs").readFileSync(__dirname+"/../apps/"+file,"utf8");
(async()=>{
  const browser=process.env.WEBKIT_BIN ? await webkit.launch({executablePath:process.env.WEBKIT_BIN}) : await chromium.launch({executablePath:process.env.CHROME_BIN});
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
      if(cmd==="update") return JSON.stringify({saved:true,revision:"r2",name:"sample.docx",directory_synced:true});
      return JSON.stringify({format:"docx",name:"sample.docx",revision:request.revision||"r1",part,parts:1,
        offset:0,blocks:["標題","項目10","項目2"].map((text,i)=>({id:"body/"+(i+1),editable:true,text,marks:[]}))});
    });
    await page.setContent(read("office/index.html")
      .replace("/* AGENTIC_OFFICE_CHROME */",read("office-suite/ribbon.css"))
      .replace("<!-- AGENTIC_OFFICE_FIND -->",read("office-suite/find.html"))
      .replace("<body>",'<body data-office-format="docx">'));
    await page.evaluate(()=>{window.webkit={messageHandlers:{documentEditor:{postMessage:v=>window.bridge(v)}}};});
    await page.addScriptTag({content:read("office/office.bundle.js")});
    await page.waitForSelector("#open:enabled",{state:"attached"});
    await page.evaluate(()=>document.querySelector("#open").click());
    await page.waitForSelector("#paragraph-asc:enabled");
    await page.selectOption("#block","1");
    await page.fill("#paragraph-count","1");
    assert(await page.isDisabled("#paragraph-asc"));
    assert(await page.isDisabled("#paragraph-reverse"));
    await page.click("#paragraph-up");
    await page.waitForSelector("#paragraph-reset:enabled");
    assert.deepEqual(requests.at(-1).paragraph_move,{start:2,count:1,to:1});
    assert.equal(await page.inputValue("#block"),"0");
    assert(await page.isDisabled("#paragraph-up"));
    await page.click("#paragraph-down");
    await page.waitForSelector("#paragraph-count:enabled");
    assert.equal(requests.at(-1).paragraph_move,null);
    assert.equal(await page.inputValue("#block"),"1");
    await page.fill("#paragraph-count","2");
    await page.click("#paragraph-asc");
    await page.waitForSelector("#paragraph-reset:enabled");
    assert.deepEqual(requests.at(-1).paragraph_sort,{start:2,count:2,descending:false});
    await page.click("#paragraph-reset");
    await page.waitForSelector("#paragraph-asc:enabled");
    assert.equal(requests.at(-1).paragraph_sort,null);
    await page.click("#paragraph-reverse");
    await page.waitForSelector("#paragraph-reset:enabled");
    assert.deepEqual(requests.at(-1).paragraph_sort,{start:2,count:2,descending:false,reverse:true});
    await page.click("#paragraph-reset");
    await page.waitForSelector("#paragraph-asc:enabled");
    await page.click("#paragraph-desc");
    await page.waitForSelector("#paragraph-reset:enabled");
    await page.evaluate(()=>document.querySelector("#update").click());
    await page.waitForSelector("#paragraph-asc:enabled");
    assert.equal(requests.find(q=>q.cmd==="update").paragraph_sort.descending,true);
    assert(await page.isDisabled("#paragraph-reset"));
    await page.fill("#text","未存的文字");
    const length=requests.length;
    await page.click("#paragraph-asc");
    await page.click("#paragraph-reverse");
    assert.equal(requests.length,length);
    assert.equal(await page.inputValue("#text"),"未存的文字");
    assert.deepEqual(errors,[]);
    await page.close();
    console.log("Word 段落範圍、排序、還原、儲存及草稿保護通過");
  } finally { await browser.close(); }
})().then(()=>process.exit(0),error=>{console.error(error);process.exit(1);});
