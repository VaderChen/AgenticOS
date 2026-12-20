"use strict";
const fs=require("node:fs");
const assert=require("node:assert/strict");
const {execFileSync}=require("node:child_process");
const {chromium,webkit}=require("playwright");
const adapter=fs.readFileSync("src/session/copy-only.js","utf8");
const apps=JSON.parse(execFileSync(process.argv[2]||"target/debug/agenticos",["--bundled-apps-json"],{maxBuffer:32<<20}));
const cases=[
 ["office.gantt","demo"],["office.calculators","example","office.weighted-average"],
 ["development.tool-profile","demo"],["development.usage-report","demo"],["development.inference-report","demo"],
 ["development.codec","convert"],["development.json","compact"],
 ["utilities.daily","example","office.percentage"],["utilities.daily","","utilities.recipe"]
];
(async()=>{
 for(const engine of [chromium,webkit]){
  const browser=await engine.launch(engine===webkit&&process.env.WEBKIT_PATH?{executablePath:process.env.WEBKIT_PATH}:{});
  try{
   for(const [id,action,child] of cases){
    const view=JSON.parse(apps.find(a=>a.id===id).package).view;
    const values=[];
    for(const native of [false,true]){
     const page=await browser.newPage({locale:"zh-TW"});
     page.setDefaultTimeout(4000);
     await page.addInitScript(native=>{
      window.sent=[];
      if(native){
       const documentEditor={postMessage(s){if(s.startsWith("page\n"))return "OK";window.sent.push(s);return window.reject?"E\tclipboard":"OK"}};
       Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor}}});
      }else Object.defineProperty(navigator,"clipboard",{value:{writeText(s){window.sent.push(s)}}});
     },native);
     await page.route("**/*",r=>{
      const js=r.request().url().endsWith("/app.js");
      return r.fulfill({body:js?adapter+view.script:view.html,contentType:js?"text/javascript":"text/html; charset=utf-8"});
     });
     await page.goto("https://app.test/");
     if(child)await page.selectOption("#tool",child);
     if(action==="convert"||action==="compact")await page.fill("#source",'{"a":"測試"}');
     if(action)await page.locator("#"+action+":visible").click();
     await page.locator("#copy:visible").click();
     const sent=await page.evaluate(()=>window.sent);
     assert.equal(sent.length,1,id);
     if(native)assert.ok(sent[0].startsWith("clip\n"));
     values.push(native?sent[0].slice(5):sent[0]);
     if(native&&id==="development.codec"){
      const events=await page.evaluate(async()=>{
       const text="字".repeat(5461)+"x";
       await navigator.clipboard.writeText(text);
       for(const bad of [text+"x","a\0b",null,""]){
        try{await navigator.clipboard.writeText(bad);return false}catch{}
       }
       window.reject=true;
       try{await navigator.clipboard.writeText("拒絕");return false}catch{}
       return !navigator.clipboard.readText&&window.sent.length===3&&window.sent[1]==="clip\n"+text;
      });
      assert.ok(events);
     }
     await page.close();
    }
    assert.ok(values[0].length);
    assert.equal(values[0],values[1],child||id);
    console.log(engine.name(),child||id,"複製內容一致",Buffer.byteLength(values[1]));
   }
  }finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
