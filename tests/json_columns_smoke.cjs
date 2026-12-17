"use strict";
// 直接讀取正式封裝，讓 WebView、CLI、轉換流程與 MCP 比對同一批資料。
const assert=require("node:assert/strict");
const {spawnSync}=require("node:child_process");
const {createHash}=require("node:crypto");
const fs=require("node:fs");
const {chromium,webkit}=require("playwright");
function run(args,input="",fail=false){
  const r=spawnSync(process.argv[2],args,{input,encoding:"utf8",timeout:30000,maxBuffer:16*1024*1024});
  assert.ifError(r.error);
  if(fail){assert.notEqual(r.status,0);assert.equal(r.stdout,"");return;}
  assert.equal(r.status,0,r.stderr);
  return r.stdout.trimEnd();
}
const pkg=JSON.parse(run(["--bundled-apps-json"])).find(item=>item.id==="development.json");
const {view}=JSON.parse(pkg.package);
const hash=createHash("sha256").update(JSON.stringify({type:"web",html:view.html,script:view.script})).digest("hex");
const routes=fs.readFileSync("apps/bundled-view-updates.tsv","utf8").split("\n").filter(r=>r.startsWith("development.json\t"));
assert(routes.length && routes.every(r=>r.endsWith("\t"+hash)));
const rows=String.raw`[{"a":9007199254740993,"2":"\n","__proto__":{"x":1,"x":2},"甲":null},{"甲":true,"__proto__":[1,2],"2":-0,"\u0061":1e999}]`;
const columns=String.raw`{"a":[9007199254740993,1e999],"2":["\n",-0],"__proto__":[{"x":1,"x":2},[1,2]],"甲":[null,true]}`;
const aligned=String.raw`[{"a":9007199254740993,"2":"\n","__proto__":{"x":1,"x":2},"甲":null},{"a":1e999,"2":-0,"__proto__":[1,2],"甲":true}]`;
const matrix=String.raw`[["a","2","__proto__","甲"],[9007199254740993,"\n",{"x":1,"x":2},null],[1e999,-0,[1,2],true]]`;
const valid=[["to-matrix",rows,matrix],["from-matrix",matrix,aligned],
 ["to-matrix","[]","[]"],["from-matrix","[]","[]"],
 ["from-matrix",' [ [""] , [false] ] ','[{"":false}]'],
 ["to-columns",rows,columns],["from-columns",columns,aligned],["to-columns","[]","{}"],["from-columns","{}","[]"],
 ["to-columns",' [ { "" : false } ] ','{"":[false]}'],["from-columns",'{"":[false]}','[{"":false}]']];
const bad=[
  ...["{}", "[{}]",'[{"a":1},{"b":2}]','[{"a":1,"a":2}]'].map(v=>["to-matrix",v]),
  ...["{}", "[[]]", '[["a"]]', '[["a"],null]', '[[1],[1]]','[["a","b"],[1]]','[["a"],[1,2]]',
      String.raw`[["a","\u0061"],[1,2]]`,JSON.stringify([["字".repeat(1500)],...Array(1000).fill([1])])].map(v=>["from-matrix",v]),
  ...["{}", "[{}]","[null]",'[{"a":null},{}]','[{"a":1},{"a":2,"b":3}]','[{"a":1,"b":null},{"a":2}]',String.raw`[{"x":1,"\u0078":2}]`].map(v=>["to-columns",v]),
  ...['[]','{"a":[]}','{"a":3}','{"a":[1],"b":[2,3]}','{"a":[1],"a":[2]}',
      JSON.stringify({["字".repeat(1500)]:Array(1000).fill(1)})].map(v=>["from-columns",v])
];
for(const [mode,text,want] of valid){
  assert.equal(run(["--json-tools",mode],text),want);
  assert.equal(run(["--transform",JSON.stringify([{op:"json",mode}])],text),want);
  const calls=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},
    {method:"notifications/initialized"},{id:2,method:"tools/call",params:{name:"json_tools",arguments:{text,mode}}}];
  const reply=run(["--mcp","--allow","json_tools"],calls.map(m=>JSON.stringify({jsonrpc:"2.0",...m})+"\n").join(""));
  assert.equal(JSON.parse(reply.split("\n").at(-1)).result.structuredContent.text,want);
}
for(const [mode,text] of bad)run(["--json-tools",mode],text,true);
for(const mode of ["to-columns","from-columns","to-matrix","from-matrix"])
  assert.match(run(["--find-tools","app:development.json param:mode="+mode]),/cli\.json_tools/);
assert.equal(run(["--transform",'[{"op":"json","mode":"to-columns"},{"op":"json","mode":"from-columns"}]'],rows),aligned);
console.log("封裝更新、CLI、轉換流程、MCP 與工具探索通過");
(async()=>{
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch(engine===webkit && process.env.WEBKIT_BIN ? {executablePath:process.env.WEBKIT_BIN}:{});
    try{
      for(const [locale,width] of [["zh-TW",820],["en",360],["ja",620],["ko",360]]){
        const page=await browser.newPage({locale,viewport:{width,height:720}});
        page.setDefaultTimeout(4000);
        const errors=[];
        page.on("pageerror",e=>errors.push(e.message));
        await page.route("**/*",route=>{
          const js=route.request().url().endsWith("/app.js");
          return route.fulfill({body:js?view.script:view.html,contentType:(js?"text/javascript":"text/html")+"; charset=utf-8"});
        });
        await page.goto("https://json.test/");
        for(const [mode,text,want] of [...valid,...bad]){
          await page.fill("#source",text);
          await page.click("#"+mode);
          assert.equal(await page.inputValue("#result"),want??"",text.slice(0,80));
          assert.equal(await page.inputValue("#source"),text);
          assert.equal(await page.isDisabled("#copy"),want===undefined);
          if(!want)assert.doesNotMatch(await page.textContent("#status"),/undefined|not defined|not a function/);
        }
        assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        assert.deepEqual(errors,[]);
        await page.close();
      }
      console.log(engine.name(),"四語、窄視窗、欄序與錯誤處理通過");
    }finally{await browser.close();}
  }
})().catch(e=>{console.error(e);process.exitCode=1;});
