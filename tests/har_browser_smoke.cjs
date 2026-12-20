"use strict";
// 只在回環介面產生測試流量。由瀏覽器匯出真實 HAR，再獨立檢查分析結果。
const http=require("node:http"),assert=require("node:assert/strict"),fs=require("node:fs");
const os=require("node:os"),path=require("node:path"),pw=require("playwright-core");
const run=require("node:child_process").execFileSync;
const bin=process.argv[2]||"target/debug/agenticos";
const server=http.createServer((req,res)=>{
 const api=req.url.startsWith("/v1/");
 res.writeHead(api&&req.url.includes("fail")?429:200,{"Content-Type":api?"application/json":"text/html","Set-Cookie":"session=PRIVATE_TOKEN"});
 setTimeout(()=>res.end(api?JSON.stringify({text:"PRIVATE_ANSWER",body:"x".repeat(82000)}):"<body>HAR</body>"),api?90:1);
});
(async()=>{
 const root=fs.mkdtempSync(path.join(os.tmpdir(),"har-report-"));
 server.listen(0,"127.0.0.1");await require("node:events").once(server,"listening");
 try{
  for(const engine of ["chromium","webkit"]){
   const browser=await pw[engine].launch(engine==="webkit"?{executablePath:process.env.WEBKIT_BIN}:{});
   const file=path.join(root,engine+".har");
   try{
    const context=await browser.newContext({recordHar:{path:file,content:"embed"}});
    const p=await context.newPage();await p.goto("http://127.0.0.1:"+server.address().port+"/");
    await p.evaluate(()=>Promise.all(["ok","fail"].map(tag=>fetch("/v1/responses?PRIVATE_QUERY="+tag,
      {method:"POST",headers:{'X-Demo':'PRIVATE_HEADER'},body:"PRIVATE_BODY"}).then(r=>r.text()))));
    await context.close();
   }finally{await browser.close()}
   const raw=fs.readFileSync(file,"utf8"),entries=JSON.parse(raw).log.entries;
   assert.ok(raw.includes("PRIVATE_QUERY")&&raw.includes("PRIVATE_ANSWER"));
   const text=run(bin,["--har-report","--current",file],{encoding:"utf8"});
   assert.ok(!/PRIVATE|127\.0\.0\.1/.test(text));
   const {summary,items}=JSON.parse(text);
   assert.equal(summary.total,entries.length);assert.equal(summary.failed,1);assert.equal(summary.ai,2);
   assert.equal(summary.p95_ms,Math.round(Math.max(...entries.map(e=>e.time))*1000)/1000);
   for(const item of items){
    const e=entries[item.index-1];
    assert.equal(e.response.status,item.status);
    assert.equal(item.timings.wait,e.timings.wait<0?null:Math.round(e.timings.wait*1000)/1000);
   }
   const endpoints=JSON.parse(run(bin,["--har-report","--current",file,"--view","endpoints","--filter","ai"]));
   assert.equal(endpoints.items[0].total,2);
   console.log(engine,"瀏覽器錄製的 HAR 通過，檔案位元組",raw.length,"請求",entries.length,"模型請求模擬",summary.ai);
  }
 }finally{server.close();fs.rmSync(root,{recursive:true,force:true})}
})().catch(e=>{console.error(e);process.exitCode=1});
