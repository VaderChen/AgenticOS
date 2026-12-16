"use strict";
// 驗證正式 WebView 封裝傳出的草稿，原生橋接器以固定回覆代替。
const {chromium,webkit}=require("playwright-core");
const assert=require("node:assert/strict");
const fs=require("node:fs");
const read=file=>fs.readFileSync(__dirname+"/../apps/"+file,"utf8");
(async()=>{
  for(const engine of [chromium,webkit]) {
  const browser=await engine.launch();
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
        if(payload.statistics) {
          requests.push(payload);
          return JSON.stringify({statistics:{words:3,characters:7,nonspace:6,paragraphs:1},
            part_statistics:{words:3}});
        }
        return JSON.stringify({format,part:1,parts:1,offset:0,blocks:[
          {id:format==="docx"?"body/1":"slide/1/1/1",editable:true,text:"",marks:[]}]});
      });
      await page.setContent(read("office/index.html")
        .replace("/* AGENTIC_OFFICE_CHROME */",read("office-suite/ribbon.css"))
        .replace("<!-- AGENTIC_OFFICE_FIND -->",read("office-suite/find.html"))
        .replace("<body>",'<body data-office-format="'+format+'">'));
      await page.evaluate(()=>{window.webkit={messageHandlers:{documentEditor:{postMessage:v=>window.bridge(v)}}};});
      await page.addScriptTag({content:read("office/office.bundle.js")});
      await page.click(format==="pptx"?"#slides":"#word");
      await page.fill("#text","中文 It's");
      await page.click("#home-tab");
      const spacing=page.locator("#line-spacing");
      assert.equal(await spacing.inputValue(),"inherit");
      await spacing.selectOption("1.5");
      assert.equal(await spacing.inputValue(),"1.5");
      await page.click("#align-center");
      await spacing.selectOption("2");
      await page.press("#text","Control+z");
      assert.equal(await spacing.inputValue(),"1.5");
      await page.press("#text","Control+y");
      assert.equal(await spacing.inputValue(),"2");
      assert.equal(await page.$eval("#text",node=>node.style.lineHeight),"2");
      const before=page.locator("#space-before"),after=page.locator("#space-after");
      await before.selectOption("6");
      await after.selectOption("12");
      await page.press("#text","Control+z");
      assert.equal(await before.inputValue(),"6");
      assert.equal(await after.inputValue(),"inherit");
      await page.press("#text","Control+y");
      assert.equal(await after.inputValue(),"12");
      const left=page.locator("#indent-left"),right=page.locator("#indent-right");
      await left.selectOption("18");
      await right.selectOption("24");
      await page.press("#text","Control+z");
      assert.equal(await left.inputValue(),"18");
      assert.equal(await right.inputValue(),"inherit");
      assert.equal(await page.$eval("#text",n=>n.style.paddingRight),"");
      await page.press("#text","Control+y");
      assert.equal(await right.inputValue(),"24");
      assert.equal(await page.$eval("#text",n=>getComputedStyle(n).paddingRight),"41px");
      const first=page.locator("#indent-first");
      await first.selectOption("24");
      assert.equal(await page.$eval("#text",n=>getComputedStyle(n).textIndent),"32px");
      await first.selectOption("-18");
      assert.equal(await page.$eval("#text",n=>getComputedStyle(n).textIndent),"-24px");
      await page.press("#text","Control+z");
      assert.equal(await first.inputValue(),"24");
      await page.press("#text","Control+y");
      assert.equal(await first.inputValue(),"-18");
      const pages=page.locator("#paragraph-pages");
      assert.equal(await pages.isVisible(),format==="docx");
      if(format==="docx"){
        const checked=value=>pages.locator('option[value="'+value+'"]').evaluate(o=>o.textContent.startsWith("✓"));
        assert.ok(await checked("keepNext:inherit"));
        await pages.selectOption("keepNext:on");
        await pages.selectOption("widowControl:off");
        await page.press("#text","Control+z");
        assert.ok(await checked("keepNext:on"));
        assert.ok(await checked("widowControl:inherit"));
        await page.press("#text","Control+y");
        assert.ok(await checked("widowControl:off"));
        await pages.selectOption("keepLines:on");
        await pages.selectOption("keepLines:inherit");
      }
      await page.click("#file-tab");
      await page.getByRole("button",{name:"字數統計"}).click();
      await page.waitForFunction(()=>document.getElementById("state").textContent.includes("字詞 3"));
      assert.equal(requests[0].edits[0].keepNext,format==="docx"?"on":undefined);
      assert.equal(requests[0].edits[0].widowControl,format==="docx"?"off":undefined);
      assert.equal(requests[0].edits[0].keepLines,undefined);
      assert.equal(requests[0].edits[0].lineSpacing,"2");
      assert.equal(requests[0].edits[0].spaceBefore,"6");
      assert.equal(requests[0].edits[0].spaceAfter,"12");
      assert.equal(requests[0].edits[0].indentLeft,"18");
      assert.equal(requests[0].edits[0].indentFirst,"-18");
      assert.equal(requests[0].edits[0].indentRight,"24");
      assert.equal(requests[0].edits[0].alignment,"center");
      assert.equal(requests[0].edits[0].text,"中文 It's");
      assert.equal(await page.inputValue("#text"),"中文 It's");
      assert.equal((await page.textContent("#state")).includes("本頁字詞"),format==="pptx");
      assert.deepEqual(errors,[]);
      console.log(engine.name(),format,"段前、段後、行距、復原、重做、對齊與草稿通過");
      await page.close();
    }
  } finally { await browser.close(); }
  }
})().catch(e=>{console.error(e);process.exitCode=1;});
