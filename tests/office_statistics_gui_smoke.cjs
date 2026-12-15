"use strict";
// 驗證正式 WebView 封裝傳出的草稿，原生橋接器以固定回覆代替。
const {chromium}=require("playwright-core");
const assert=require("node:assert/strict");
const fs=require("node:fs");
const read=file=>fs.readFileSync(__dirname+"/../apps/"+file,"utf8");
(async()=>{
  const browser=await chromium.launch({executablePath:process.env.CHROME_BIN});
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
          {id:"p1",editable:true,text:"",marks:[]}]});
      });
      await page.setContent(read("office/index.html")
        .replace("/* AGENTIC_OFFICE_CHROME */",read("office-suite/ribbon.css"))
        .replace("<!-- AGENTIC_OFFICE_FIND -->",read("office-suite/find.html"))
        .replace("<body>",'<body data-office-format="'+format+'">'));
      await page.evaluate(()=>{window.webkit={messageHandlers:{documentEditor:{postMessage:v=>window.bridge(v)}}};});
      await page.addScriptTag({content:read("office/office.bundle.js")});
      await page.click(format==="pptx"?"#slides":"#word");
      await page.fill("#text","中文 It's");
      await page.getByRole("button",{name:"字數統計"}).click();
      await page.waitForFunction(()=>document.getElementById("state").textContent.includes("字詞 3"));
      assert.equal(requests[0].edits[0].text,"中文 It's");
      assert.equal(await page.inputValue("#text"),"中文 It's");
      assert.equal((await page.textContent("#state")).includes("本頁字詞"),format==="pptx");
      assert.deepEqual(errors,[]);
      console.log(format,"介面與草稿通過");
      await page.close();
    }
  } finally { await browser.close(); }
})().catch(e=>{console.error(e);process.exitCode=1;});
