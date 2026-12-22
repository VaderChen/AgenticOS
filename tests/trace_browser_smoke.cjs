// 只錄製新開的離線分頁。原始追蹤保留於測試程序記憶體，不寫入磁碟。
"use strict";
const {chromium}=require("playwright-core");
const assert=require("node:assert/strict");
const {execFileSync}=require("node:child_process");
const bin=process.argv[2]||"target/debug/agenticos";
(async()=>{
 const browser=await chromium.launch();
 try{
  const page=await browser.newPage(),cdp=await page.context().newCDPSession(page);
  await page.route("**/*",route=>route.abort());
  await page.setContent("<main></main>");
  const events=[];
  cdp.on("Tracing.dataCollected",({value})=>events.push(...value));
  await cdp.send("Tracing.start",{categories:"devtools.timeline,blink.user_timing",transferMode:"ReportEvents"});
  await page.evaluate(async()=>{
   const box=document.querySelector("main");
   for(let i=0;i<5;i++){
    await new Promise(r=>requestAnimationFrame(r));
    box.style.width=(400+i)+"px";
    box.textContent="PRIVATE".repeat(200);
    box.getBoundingClientRect();
   }
  });
  const done=new Promise(resolve=>cdp.once("Tracing.tracingComplete",resolve));
  await cdp.send("Tracing.end");await done;
  const input=JSON.stringify({traceEvents:events});
  const out=execFileSync(bin,["--trace-report","--current","-","--view","groups","--query","Layout"],{input,encoding:"utf8"});
  const report=JSON.parse(out),layout=report.items.find(x=>x.name==="Layout");
  assert(layout?.total>=4&&layout.p95_us>=0&&!out.includes("PRIVATE"));
  console.log("Chromium 實際錄製及匯入通過，原始事件",events.length,"計時事件",report.summary.total,"Layout",layout.total,"筆");
 }finally{await browser.close()}
})().catch(e=>{console.error(e);process.exitCode=1});
