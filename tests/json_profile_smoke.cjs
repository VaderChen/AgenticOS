"use strict";
const assert=require("node:assert/strict");
const fs=require("node:fs");
const {spawnSync}=require("node:child_process");
const {chromium,webkit}=require("playwright");
const binary=process.argv[2]||"target/debug/agenticos";
function invoke(args,input=""){
  const run=spawnSync(binary,args,{input,encoding:"utf8",maxBuffer:16*1024*1024});
  assert.equal(run.status,0,run.stderr);
  return run.stdout.trimEnd();
}
const pkg=JSON.parse(JSON.parse(invoke(["--bundled-apps-json"])).find(a=>a.id==="development.json").package);
const view=pkg.view;
const digest=require("node:crypto").createHash("sha256").update(JSON.stringify({type:"web",html:view.html,script:view.script})).digest("hex");
const upgrades=fs.readFileSync("apps/bundled-view-updates.tsv","utf8").split("\n").filter(row=>row.startsWith("development.json\t"));
assert.ok(upgrades.length && upgrades.every(row=>row.split("\t")[2]===digest));
const rows=['{"id":1e999,"__proto__":null}','{"id":"01","__proto__":[0]}','{"id":false,"__proto__":{"hidden":2}}','{}'];
const cases=[["profile","["+rows.join(",")+"]"],["profile-jsonl",rows.join("\r\n \t\n")]];
for(const query of ["JSON 欄位分析","JSONL 欄位分析","JSON field profile","JSON フィールド分析","JSON 필드 분석"]){
  const tool=JSON.parse(invoke(["--find-tools",query,"--limit","1","--json"])).matches[0].tool;
  assert.equal(tool.name,"json_tools",query);
  for(const [mode] of cases)assert.ok(tool.parameters.properties.mode.enum.includes(mode));
}
if(process.argv.includes("--discovery-only"))process.exit(0);
let reference;
if(!process.argv.includes("--gui-only")){
  for(const [mode,text] of cases){
    const output=invoke(["--json-tools",mode],text);
    reference??=output;
    assert.equal(output,reference);
    assert.deepEqual(JSON.parse(output),{records:4,fields:[
      {name:"id",missing:1,nulls:0,booleans:1,numbers:1,strings:1,arrays:0,objects:0},
      {name:"__proto__",missing:1,nulls:1,booleans:0,numbers:0,strings:0,arrays:1,objects:1}
    ]});
    assert.equal(invoke(["--transform",JSON.stringify([{op:"json",mode}])],text),reference);
    const requests=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},
      {method:"notifications/initialized"},{id:2,method:"tools/call",params:{name:"json_tools",arguments:{text,mode}}}];
    const answer=invoke(["--mcp","--allow","json_tools"],requests.map(r=>JSON.stringify({jsonrpc:"2.0",...r})+"\n").join(""));
    assert.equal(JSON.parse(answer.split("\n").at(-1)).result.structuredContent.text,reference);
  }
  console.log("JSON 與 JSONL 的 CLI、轉換流程及 MCP 欄位統計一致");
}else reference=invoke(["--json-tools","profile"],cases[0][1]);
async function check(engine){
  const browser=await engine.launch();
  try{
    for(const [locale,width] of [["zh-TW",820],["en",360],["ja",620],["ko",360]]){
      const page=await browser.newPage({locale,viewport:{width,height:650}});
      page.setDefaultTimeout(3500);
      const errors=[];
      page.on("pageerror",e=>errors.push(e.message));
      await page.route("**/*",route=>{
        const js=route.request().url()==="https://json.test/app.js";
        return route.fulfill({body:js?view.script:view.html,contentType:(js?"text/javascript":"text/html")+"; charset=utf-8"});
      });
      await page.goto("https://json.test/");
      for(const [mode,text] of cases){
        if(mode.endsWith("-jsonl"))await page.click("#jsonl");
        await page.fill("#source",text);
        await page.click("#"+mode);
        assert.equal(await page.inputValue("#result"),reference);
        assert.equal(await page.locator("#profile-view tbody tr").count(),2);
        assert.equal(await page.locator(".mixed").count(),2);
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        await page.click("#profile-toggle");
        assert.ok(await page.isVisible("#result"));
      }
      await page.fill("#source",'{}\n\n{"a":1,"\\u0061":2}');
      await page.click("#profile-jsonl");
      assert.match(await page.textContent("#status"),/JSONL 3/);
      assert.equal(await page.inputValue("#result"),"");
      await page.click("#jsonl");
      await page.fill("#source",JSON.stringify([Object.fromEntries(Array.from({length:101},(_,i)=>["col"+i,i]))]));
      await page.click("#profile");
      assert.equal(await page.locator("#profile-view tbody tr").count(),100);
      await page.click("#next");
      assert.equal(await page.locator("#profile-view tbody tr").count(),1);
      assert.equal(JSON.parse(await page.inputValue("#result")).fields.length,101);
      await page.click("#prev");
      await page.fill("#source","[]");
      await page.click("#profile");
      assert.ok(await page.isHidden("#profile-nav"));
      assert.equal(JSON.parse(await page.inputValue("#result")).records,0);
      assert.deepEqual(errors,[]);
      await page.close();
      console.log(engine.name(),locale,width,"欄位分析與分頁通過");
    }
  }finally{await browser.close();}
}
check(chromium).then(()=>check(webkit)).catch(e=>{console.error(e);process.exitCode=1;});
