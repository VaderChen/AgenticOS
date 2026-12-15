"use strict";
// 使用實際封裝核對四語、複製、管線與兩種 MCP 目錄。
const assert=require("node:assert/strict");
const {execFileSync}=require("node:child_process");
const {webkit,chromium}=require("playwright");
const run=(args,input="")=>execFileSync(process.argv[2],args,{input,encoding:"utf8",maxBuffer:16*1024*1024});
const cases=[
  ["asc","圖10\r\n圖02\r圖2\n圖1","圖1\n圖02\n圖2\n圖10"],
  ["desc","a9007199254740992\na9007199254740993\na02\na2","a9007199254740993\na9007199254740992\na02\na2"],
  ["unique","a\na\nA\n\n\n","a\nA\n\n"],
  ["duplicates","乙\n甲\n甲\n丙\n乙\n甲","乙\n甲"],
  ["reverse","\n甲\n🌏","🌏\n甲\n\n"],
  ["trim","\u0085A   B　\n 甲 ","A   B\n甲"],
  ["nonblank","　\n 甲 \n\n\t\n"," 甲 \n"],
];
const steps=["trim","nonblank","unique","asc"].map(mode=>({op:"text_lines",mode}));
assert.equal(run(["--transform",JSON.stringify(steps)]," X10\n\nX2\n X2 "),"X2\nX10");
for(const [mode,text,want] of cases){
  assert.equal(JSON.parse(run(["--local-tool","text_lines"],JSON.stringify({text,mode}))).text,want);
}
for(const deferred of [false,true]){
  const msgs=[{id:0,method:"initialize",params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"}];
  [...cases,["invalid","abc"]].forEach(([mode,text],i)=>{
    const call={name:"text_lines",arguments:{mode,text}};
    msgs.push({id:i+1,method:"tools/call",params:deferred?{name:"agenticos.call",arguments:call}:call});
  });
  const replies=run(["--mcp","--allow","text_lines","--parallel-queries",...(deferred?["--defer-tools"]:[])],msgs.map(m=>JSON.stringify({jsonrpc:"2.0",...m})+"\n").join(""));
  const byId=new Map(replies.trim().split("\n").map(s=>{const r=JSON.parse(s);return [r.id,r.result]}));
  cases.forEach((c,i)=>assert.equal(byId.get(i+1).structuredContent.text,c[2]));
  assert.ok(byId.get(cases.length+1).isError);
}
const {view}=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="office.text-stats").package);
(async()=>{
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch();
    try{
      for(const locale of ["zh-TW","en-US","ja-JP","ko-KR"]){
        const page=await browser.newPage({locale,viewport:{width:344,height:540}});
        page.setDefaultTimeout(3000);
        await page.setContent(view.html.replace('<script defer src="/app.js"></script>',""));
        await page.evaluate(()=>{window.webkit={messageHandlers:{documentEditor:{postMessage:async s=>{window.clip=s;return "OK"}}}}});
        await page.addScriptTag({content:view.script});
        for(const [index,[,text,want]] of cases.entries()){
          // WebKit 的鍵盤模擬會把 CRLF 當兩次 Enter。先核對 textarea 實際收到的行。
          const normalized=text.replace(/\r\n?/g,"\n");
          await page.fill("#input",normalized);
          assert.equal(await page.inputValue("#input"),normalized);
          await page.selectOption("select",{index:4+index});
          assert.equal(await page.inputValue("textarea[readonly]"),want);
          assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
          await page.click("#copy");
          assert.equal(await page.evaluate(()=>window.clip),"clip\n"+want);
        }
        await page.click("section button");
        assert.equal(await page.inputValue("#input")," 甲 \n");
        await page.selectOption("select",{index:0});
        assert.equal(await page.locator("dd").count(),6);
        await page.close();
      }
      console.log(engine.name(),"四語逐行整理通過");
    }finally{await browser.close()}
  }
})().catch(e=>{console.error(e);process.exitCode=1});
