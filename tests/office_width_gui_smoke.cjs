"use strict";
// 驗證正式 WebView 封裝傳出的草稿，原生橋接器以固定回覆代替。
const {chromium,webkit}=require("playwright-core");
const assert=require("node:assert/strict");
const fs=require("node:fs");
const read=file=>fs.readFileSync(__dirname+"/../apps/"+file,"utf8");
(async()=>{
  for(const engine of [chromium,webkit]){
  const browser=await engine.launch(engine===webkit ? {executablePath:process.env.GAMES_WEBKIT_BIN} : {});
  try {
    for(const format of ["docx","pptx"]) {
      const page=await browser.newPage({locale:"zh-TW",viewport:{width:760,height:640}});
      page.setDefaultTimeout(3500);
      const errors=[],requests=[];
      page.on("pageerror",e=>errors.push(e.message));
      await page.exposeFunction("bridge",raw=>{
        const [command,body]=raw.split("\n");
        if(command==="status") return JSON.stringify({docx:true,pptx:true});
        const payload=JSON.parse(body||"{}");
        if(payload.search) {
          requests.push(payload.search);
          return JSON.stringify({matches:[{id:"p1",offset:0,part:1,snippet:"ＡＢＣ",snippet_start:0,snippet_end:3}],next_cursor:null,count:0});
        }
        return JSON.stringify({format,part:1,parts:1,offset:0,blocks:[
          {id:"p1",editable:true,text:"",marks:[]}]});
      });
      await page.setContent(read("office/index.html")
        .replace("/* AGENTIC_OFFICE_CHROME */",read("office-suite/ribbon.css"))
        .replace("<!-- AGENTIC_OFFICE_FIND -->",read("office-suite/find.html"))
        .replace("<body>",'<body data-office-format="'+format+'">'));
      await page.evaluate(()=>{window.webkit={messageHandlers:{documentEditor:{postMessage:v=>window.bridge(v)}}};});
      await page.addScriptTag({content:read("office/office.bundle.js")});
      await page.click(format==="pptx"?"#slides":"#word");
      await page.keyboard.press("Control+f");
      await page.fill("#find-query","ABC");
      await page.click("#find-submit");
      await page.waitForSelector("#find-results mark");
      assert(!requests[0].ignore_width);
      await page.check("#ignore-width");
      assert.equal(await page.locator("#find-results mark").count(),0);
      await page.click("#find-submit");
      await page.waitForSelector("#find-results mark");
      assert.equal(requests[1].ignore_width,true);
      assert.equal(await page.textContent("#find-results mark"),"ＡＢＣ");
      assert(!requests[1].flexible_spaces);
      await page.check("#flexible-spaces");
      assert.equal(await page.locator("#find-results mark").count(),0);
      await page.fill("#find-query","ABC DEF");
      await page.click("#find-submit");
      await page.waitForSelector("#find-results mark");
      assert.equal(requests[2].flexible_spaces,true);
      assert.equal(requests[2].query,"ABC DEF");
      assert(await page.locator("#office-find").evaluate(d=>d.scrollWidth<=d.clientWidth));
      await page.click("#replace-tools summary");
      await page.fill("#replacement","XYZ");
      await page.click("#replace-all");
      await page.waitForFunction(()=>!document.getElementById("replace-all").disabled);
      assert.equal(requests[3].ignore_width,true);
      assert.equal(requests[3].flexible_spaces,true);
      assert.equal(requests[3].replace_all,"XYZ");
      assert.deepEqual(errors,[]);
      console.log(engine.name(),format,"全半形與彈性空白搜尋及取代選項通過");
      await page.close();
    }
  } finally { await browser.close(); }
  }
})().catch(e=>{console.error(e);process.exitCode=1;});
