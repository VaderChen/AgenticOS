"use strict";
const {chromium,webkit}=require("playwright");
const {execFileSync}=require("node:child_process");
const assert=require("node:assert/strict");
const read=file=>require("node:fs").readFileSync(file,"utf8");
const apps=JSON.parse(execFileSync(process.argv[2],["--bundled-apps-json"],{encoding:"utf8",maxBuffer:16*1024*1024}));
const pkg=JSON.parse(apps.find(app=>app.id==="office.documents").package).view;
const path="/tmp/季度營運計畫.docx";
async function run(engine){
  const browser=await engine.launch(engine===webkit && process.env.WEBKIT_BIN?{executablePath:process.env.WEBKIT_BIN}:{});
  try{
    const errors=[],page=await browser.newPage({viewport:{width:1190,height:755},locale:"zh-TW"});
    page.setDefaultTimeout(22000);
    page.on("pageerror",err=>{console.error(err);errors.push(err.message);});
    await page.exposeFunction("docHost",raw=>{
      const [action,json]=raw.split("\n");
      if(action==="status") return JSON.stringify({docx:true,pptx:true});
      return execFileSync(process.argv[2],["--office","read",path,"--stdin"],{input:json||"{}",encoding:"utf8",timeout:30000});
    });
    const template=read("apps/office/index.html");
    await page.setContent(pkg.html
    .replace("<!-- AGENTIC_EDITOR_RIBBON -->",()=>template.match(/<header class="office-ribbon">[\s\S]*?<\/header>/)[0].replaceAll(">\n<","><"))
    .replace("/* AGENTIC_EDITOR_STYLE */",()=>template.split("<style>")[1].split("</style>")[0])
    .replace("<!-- AGENTIC_EDITOR_TRANSLATIONS -->",()=>template.split('<template id="office-translations">')[1].split("</template>")[0])
    .replace("/* AGENTIC_OFFICE_CHROME */",read("apps/office-suite/ribbon.css"))
    .replace("<!-- AGENTIC_OFFICE_FIND -->",read("apps/office-suite/find.html")));
    await page.addStyleTag({content:read("linux/webview/controls.css")});
    await page.evaluate(()=>window.webkit={messageHandlers:{documentEditor:{postMessage:raw=>window.docHost(raw)}}});
    await page.addScriptTag({content:pkg.script});
    await page.addScriptTag({content:read("linux/webview/controls.js")});
    await page.click("#open");
    await page.click("#view-tab");
    await page.click("#word-navigation");
    await page.waitForSelector("#outline-list button");
    const rows=page.locator("#outline-list button:visible");
    assert.equal(await rows.count(),10);
    await page.selectOption("#outline-depth","1");
    assert.equal(await rows.count(),3);
    await page.fill("#outline-filter","下季");
    assert.equal(await rows.count(),1);
    await page.press("#outline-filter","Enter");
    await page.waitForFunction(()=>document.querySelector("#text").value==="下季規劃");
    await page.fill("#outline-filter","");
    await page.selectOption("#outline-depth","9");
    assert.equal(await page.textContent("#outline-list [aria-current]"),"下季規劃");
    await page.click("#home-tab");
    assert.equal(await page.inputValue("#outline-level"),"inherit");
    const ready=()=>page.waitForSelector("#outline-level:enabled");
    await page.selectOption("#outline-level","body");
    await ready();
    assert.equal(await rows.count(),9);
    await page.click("#undo");
    await ready();
    assert.equal(await rows.count(),10);
    await page.press("#text","Control+Alt+Digit3");
    await ready();
    assert.equal(await page.inputValue("#outline-level"),"3");
    assert.equal(await page.getAttribute("#outline-list [aria-current]","data-level"),"3");
    if(process.env.OFFICE_SCREENSHOTS) await page.screenshot({path:process.env.OFFICE_SCREENSHOTS+"/word-"+engine.name()+".png"});
    await page.fill("#outline-filter","下季");
    assert.equal(await rows.count(),1);
    await page.fill("#text","下一季工作規劃");
    await page.click("#apply");
    assert.equal(await page.textContent("#outline-list [aria-current]"),"下一季工作規劃");
    assert.equal(await rows.count(),0);
    await page.click("#undo");
    assert.equal(await rows.count(),1);
    assert.equal(await page.textContent("#outline-list [aria-current]"),"下季規劃");
    await page.setViewportSize({width:375,height:675});
    assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
    await page.click("#outline-close");
    assert(!await page.isVisible("#word-outline"));
    assert.deepEqual(errors,[]);
    console.log(engine.name(),"內嵌文件導覽、層級、搜尋、跨頁跳轉、修改與復原通過");
  }finally{await browser.close();}
}
(async()=>{for(const engine of [chromium,webkit]) await run(engine);})().catch(e=>{console.error(e);process.exitCode=1;});
