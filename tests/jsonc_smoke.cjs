"use strict";
// 以同一份含註解的設定核對原文、嚴格驗證、桌面、管線及 MCP。
const assert=require("node:assert/strict");
const fs=require("node:fs");
const {spawnSync}=require("node:child_process");
const binary=process.argv[2]||"target/debug/agenticos";
function invoke(args,input,fail=false){
  const r=spawnSync(binary,args,{input,encoding:"utf8",maxBuffer:5*1024*1024,timeout:15000});
  if(r.error)throw r.error;
  if(fail){
    assert.ok(r.status>0,input);
    assert.equal(r.stdout,"");
  }else assert.equal(r.status,0,r.stderr);
  return r.stdout.trimEnd();
}
const mode="from-jsonc";
const input="\uFEFF"+String.raw`// 設定
{
  "url": "https://example.org/*path*/,}",
  "raw": ["\"//", "\\", "\u002f", /* 保留順序
  */ 9007199254740993, 1e999, -0,],
  "url": null, // 同名鍵
} /* end */`;
const want=String.raw`{
  "url": "https://example.org/*path*/,}",
  "raw": [
    "\"//",
    "\\",
    "\u002f",
    9007199254740993,
    1e999,
    -0
  ],
  "url": null
}`;
const invalid=["{,}","[,]","[1,,]","[1,/**/,]","{\"a\":,}","[1/* x */2]","tr/**/ue","{}/*","/*/","// only","{'x':3}","[1, // missing","[1,\u00a0]"];
const pkg=JSON.parse(JSON.parse(invoke(["--bundled-apps-json"])).find(a=>a.id==="development.json").package);
const hash=require("node:crypto").createHash("sha256").update(JSON.stringify(pkg.view)).digest("hex");
const updates=fs.readFileSync("apps/bundled-view-updates.tsv","utf8").split("\n").filter(r=>r.startsWith("development.json\t"));
assert.ok(updates.length&&updates.every(r=>r.split("\t")[2]===hash));
if(!process.argv.includes("--gui")){
  for(const q of ["JSONC 轉 JSON","strip JSON comments","JSON コメント削除","JSON 주석 제거"]){
    const hit=JSON.parse(invoke(["--find-tools",q,"--limit","1","--json"])).matches[0].tool;
    assert.equal(hit.name,"json_tools",q);
    assert.ok(hit.parameters.properties.mode.enum.includes(mode));
  }
  for(const v of invalid)invoke(["--json-tools",mode],v,true);
  for(const v of ["[1,]","// note\n1"])invoke(["--json-tools","validate"],v,true);
  assert.equal(invoke(["--json-tools",mode],input),want);
  assert.equal(invoke(["--json-tools",mode],"// 🐈\rfalse // 文"),"false");
  assert.equal(invoke(["--transform",JSON.stringify([{op:"json",mode}])],input),want);
  const messages=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},
    {method:"notifications/initialized"},{id:2,method:"tools/call",params:{name:"json_tools",arguments:{text:input,mode}}}];
  const raw=messages.map(m=>JSON.stringify({jsonrpc:"2.0",...m})+"\n").join("");
  const answer=invoke(["--mcp","--allow","json_tools"],raw);
  assert.equal(JSON.parse(answer.split("\n").at(-1)).result.structuredContent.text,want);
  console.log("JSONC 的 CLI、MCP、工具搜尋與轉換管線通過");
}
async function gui(){
  const {chromium,webkit}=require("playwright");
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch();
    try{
      for(const [locale,width] of [["zh-TW",820],["en",360],["ja",620],["ko",360]]){
        const page=await browser.newPage({locale,viewport:{width,height:650}});
        page.setDefaultTimeout(4000);
        const errors=[];
        page.on("pageerror",e=>errors.push(e.message));
        await page.route("**/*",route=>{
          const js=route.request().url().endsWith("/app.js");
          return route.fulfill({body:js?pkg.view.script:pkg.view.html,contentType:(js?"text/javascript":"text/html")+"; charset=utf-8"});
        });
        await page.goto("https://json.test/");
        await page.fill("#source",input);
        await page.click("#from-jsonc");
        assert.equal(await page.inputValue("#result"),want);
        assert.equal(await page.inputValue("#source"),input);
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        for(const value of locale==="zh-TW"?invalid:["/*"]){
          await page.fill("#source",value);
          await page.click("#from-jsonc");
          assert.equal(await page.inputValue("#result"),"");
          assert.ok(await page.isDisabled("#copy"));
        }
        assert.deepEqual(errors,[]);
        await page.close();
        console.log(engine.name(),locale,width,"通過");
      }
    }finally{await browser.close();}
  }
}
if(!process.argv.includes("--cli"))gui().catch(e=>{console.error(e);process.exitCode=1;});
