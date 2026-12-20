"use strict";
const {spawnSync}=require("node:child_process");
const assert=require("node:assert/strict");
const binary=process.argv[2]||"target/debug/agenticos";
function call(args,input){
  const r=spawnSync(binary,args,{input,encoding:"utf8",maxBuffer:32*1024*1024});
  assert.equal(r.status,0,r.stderr);
  return r.stdout;
}
const id="development.frame-memory",name="frame_memory";
const app=JSON.parse(JSON.parse(call(["--bundled-apps-json"])).find(a=>a.id===id).package);
for(const q of ["app:"+id,...Object.values(app.name),"顯存估算","pixel stride"]){
  assert.equal(JSON.parse(call(["--find-tools",q,"--limit","1","--json"])).matches[0]?.tool.name,name,q);
}
const cases=["nv12","p010","rgb565","rgb8","rgba8","rgba16f"].map((format,i)=>({
  size:i===4?"1920x1080":"5x3",format,alignment:i===4?"256":"8",buffers:"3",fps:"60"
}));
cases.push({size:"100000x100000",format:"rgba16f",alignment:"4096",buffers:"16",fps:"1000"});
const expected=cases.map(args=>{
  const output=JSON.parse(call(["--frame-memory",...Object.values(args)]));
  assert.deepEqual(JSON.parse(call(["--local-tool",name,JSON.stringify(args)])),output);
  assert.equal(output.total_bytes,output.frame_bytes*output.buffers);
  assert.equal(output.write_bytes_per_second,output.frame_bytes*output.fps);
  return output;
});
assert.deepEqual(expected.slice(0,6).map(v=>v.frame_bytes),[40,80,48,48,8294400,120]);
assert.deepEqual(expected.slice(0,2).map(v=>v.padding_bytes),[13,26]);
assert.equal(expected[6].frame_bytes,80281600000);
const plan={calls:cases.slice(0,2).map(args=>({name,arguments:args})),outputs:{
  first:{from:0,pointer:"/total_bytes"},second:{from:1,pointer:"/planes/1/stride"}
}};
assert.deepEqual(JSON.parse(call(["--local-tool","--calculate-flow"],JSON.stringify(plan))).result,
                 {first:120,second:16});
for(const mode of ["direct","deferred","desktop"]){
  const deferred=mode==="deferred";
  const requests=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"}];
  const invalid=[{alignment:"3"},{size:"0x1"},{format:"yuv"},{buffers:"17"},{fps:"2.5"}];
  for(const [i,args] of [...cases,...invalid.map(x=>({...cases[0],...x}))].entries()){
    const params={name,arguments:args};
    requests.push({id:i+2,method:"tools/call",params:deferred?{name:"agenticos.call",arguments:params}:params});
  }
  const responses=call(mode==="desktop"?["--mcp","--desktop-agent"]:["--mcp","--allow",name,...(deferred?["--defer-tools"]:[])],
    requests.map(r=>JSON.stringify({jsonrpc:"2.0",...r})).join("\n")+"\n").trim().split("\n").map(JSON.parse);
  for(const [i,r] of requests.slice(2).entries()){
    const result=responses.find(x=>x.id===r.id).result;
    if(i<cases.length)assert.deepEqual(result.structuredContent,expected[i]);else assert.ok(result.isError);
  }
}
console.log("畫格估算、工具搜尋、CLI、一般、按需與桌面 MCP 通過");
(async()=>{
  const {chromium,webkit}=require("playwright");
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch(engine===webkit && process.env.WEBKIT_PATH?{executablePath:process.env.WEBKIT_PATH}:{});
    try{
      for(const [locale,width] of [["zh-TW",800],["en",360],["ja",375],["ko",560]]){
        const page=await browser.newPage({locale,viewport:{width,height:600}});
        await page.addInitScript(()=>Object.defineProperty(navigator,"clipboard",{value:{writeText:s=>window.copied=s}}));
        await page.route("**/*",route=>{
          const js=route.request().url().endsWith("/app.js");
          return route.fulfill({body:js?app.view.script:app.view.html,contentType:js?"text/javascript; charset=utf-8":"text/html; charset=utf-8"});
        });
        await page.goto("https://frame.test/");
        assert.equal(await page.title(),app.name[locale]);
        assert.equal(await page.locator("h1").textContent(),app.name[locale]);
        assert.equal(await page.locator("#total").textContent(),"23.73 MiB");
        for(const [i,args] of cases.entries()){
          const out=await page.evaluate(args=>{
            const [width,height]=args.size.split("x");
            for(const key of ["width","height","format","alignment","buffers","fps"])
              document.getElementById(key).value=({width,height,...args})[key];
            document.getElementById("width").dispatchEvent(new Event("input",{bubbles:true}));
            document.getElementById("copy").click();
            return JSON.parse(window.copied);
          },args);
          assert.deepEqual(out,expected[i]);
          assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        }
        await page.fill("#width","0");
        assert.ok(await page.isDisabled("#copy"));
        assert.ok(await page.isHidden("#result"));
        await page.click("nav button:last-child");
        assert.equal(await page.inputValue("#width"),"3840");
        assert.equal(await page.inputValue("#height"),"2160");
        assert.ok(await page.isEnabled("#copy"));
        await page.click("#reset");
        assert.equal(await page.locator("#total").textContent(),"23.73 MiB");
        if(process.env.FRAME_SCREEN&&locale==="zh-TW")await page.screenshot({path:process.env.FRAME_SCREEN});
        if(locale==="zh-TW"){
          await page.evaluate(()=>{
            window.copied=null;
            const documentEditor={postMessage(text){window.message=text;return window.reply}};
            Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor}}});
            window.reply="OK";
          });
          await page.click("#copy");
          const message=await page.evaluate(()=>window.message);
          assert.ok(message.startsWith("clip\n"));
          assert.deepEqual(JSON.parse(message.slice(5)),expected[4]);
          assert.equal(await page.textContent("#copy"),"已複製");
          await page.evaluate(()=>{window.reply="E\tunavailable"});
          await page.click("#copy");
          assert.equal(await page.textContent("#copy"),"複製失敗");
          assert.equal(await page.evaluate(()=>window.copied),null);
        }
        await page.close();
      }
      console.log(engine.name(),"四語介面與 CLI 估算一致");
    }finally{await browser.close()}
  }
})().catch(e=>{console.error(e);process.exitCode=1});
