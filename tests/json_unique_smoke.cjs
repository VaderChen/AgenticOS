"use strict";
// 同一批原始字面值跨桌面、CLI、管線和 MCP 比對，避免以 JS 數值重建樣本。
const assert=require("node:assert/strict");
const fs=require("node:fs");
const {spawnSync}=require("node:child_process");
const {createHash}=require("node:crypto");
const first='{"b":[{"z":9007199254740993,"a":1e999}],"a":"x y"}';
const kept=[first,'{"a":1,"a":2}','{"a":2,"a":1}',"1","1.0","-0","0","null","[]","{}",
  "[1,2]","[2,1]",'"a"','"\\u0061"','"a\\nb"'];
const rows=[...kept,'{ "a":"x y", "b":[{"a":1e999,"z":9007199254740993}] }',...kept];
const reversed=[...kept,'{"a":"x y","b":[{"a":1e999,"z":9007199254740993}]}',...kept].reverse();
// 最高頻的物件排在第二筆，驗證依次數排序及同次數的原始順序。
const samples=[rows[1],rows[0],...rows.slice(2)];
const freq="["+kept.map((value,i)=>`{"value":${value},"count":${i===0?3:2}}`).join(",")+"]";
const cases=[["transpose",'[ [9007199254740993,1e999,"x,y"],[-0,{"a":1,"a":2},[1,2]] ]',
             '[[9007199254740993,-0],[1e999,{"a":1,"a":2}],["x,y",[1,2]]]'],
             ["transpose","[]","[]"],
             ["frequency","["+samples.join(",")+"]",freq],
             ["frequency-jsonl",samples.join("\r\n \t\r\n"),freq],
             ["unique","["+rows.join(",\n")+"]","["+kept.join(",")+"]"],
             ["unique-jsonl",rows.join("\r\n \t\r\n"),kept.join("\n")],
             ["reverse","["+rows.join(",\n")+"]","["+reversed.join(",")+"]"],
             ["reverse-jsonl",rows.join("\r\n \t\r\n"),reversed.join("\n")]];
const binary=process.argv[2];
const invoke=(args,input="",fail=false)=>{
  const r=spawnSync(binary,args,{input,encoding:"utf8",maxBuffer:16*1024*1024,timeout:30000});
  assert.ifError(r.error);
  if(fail){assert.notEqual(r.status,0);assert.equal(r.stdout,"");return r.stderr;}
  assert.equal(r.status,0,r.stderr);
  return r.stdout;
};
const view={type:"web",html:fs.readFileSync("apps/json-tools/index.html","utf8"),
  script:fs.readFileSync("apps/json-tools/tools.js","utf8")};
const digest=createHash("sha256").update(JSON.stringify(view)).digest("hex");
const routes=fs.readFileSync("apps/bundled-view-updates.tsv","utf8").trim().split("\n")
  .filter(r=>r.startsWith("development.json\t"));
assert.ok(routes.length && routes.every(r=>r.endsWith("\t"+digest)));
if(binary){
  const app=JSON.parse(JSON.parse(invoke(["--bundled-apps-json"])).find(a=>a.id==="development.json").package);
  assert.deepEqual(app.view,view);
  for(const [mode,text,want] of cases){
    assert.equal(invoke(["--json-tools",mode],text),want+"\n");
    assert.equal(invoke(["--transform",JSON.stringify([{op:"json",mode}])],text).trimEnd(),want);
    const calls=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},
      {method:"notifications/initialized"},{id:2,method:"tools/call",params:{name:"json_tools",arguments:{text,mode}}}];
    const out=invoke(["--mcp","--allow","json_tools"],calls.map(r=>JSON.stringify({jsonrpc:"2.0",...r})+"\n").join(""));
    assert.equal(JSON.parse(out.trimEnd().split("\n").at(-1)).result.structuredContent.text,want);
  }
  assert.equal(invoke(["--json-tools","frequency"],"[]"),"[]\n");
  assert.equal(invoke(["--json-tools","frequency-jsonl"],"\n \r\n"),"[]\n");
  assert.match(invoke(["--json-tools","frequency-jsonl"],"1\n\n{",true),/第 3 行/);
  invoke(["--json-tools","frequency"],"{}",true);
  for(const bad of ["[[]]","[1,2]","[[1],[2,3]]"])invoke(["--json-tools","transpose"],bad,true);
  assert.equal(invoke(["--json-tools","reverse-jsonl"],"\r\n \n"),"");
  assert.equal(invoke(["--json-tools","reverse"]," [ ] "),"[]\n");
  assert.match(invoke(["--json-tools","reverse-jsonl"],"1\n\n{\n[",true),/第 3 行/);
  invoke(["--json-tools","reverse"],"{}",true);
  assert.equal(invoke(["--json-tools","unique-jsonl"],"\r\n \n"),"");
  assert.equal(invoke(["--json-tools","unique"]," [ ] "),"[]\n");
  assert.match(invoke(["--json-tools","unique-jsonl"],"1\n\n{",true),/3/);
  invoke(["--json-tools","unique"],"{}",true);
  console.log("內嵌 JSON 工具、CLI、轉換流程、MCP 和錯誤處理通過");
}else{
  const {chromium,webkit}=require("playwright");
  (async()=>{
    for(const engine of [chromium,webkit].filter(e=>!process.env.JSON_TEST_BROWSER||e.name()===process.env.JSON_TEST_BROWSER)){
      const browser=await engine.launch();
      try{
        for(const [locale,width] of [["zh-TW",820],["en",360],["ja",620],["ko",360]]){
          const page=await browser.newPage({locale,viewport:{width,height:650}});
          page.setDefaultTimeout(4000);
          const errors=[];
          page.on("pageerror",e=>errors.push(e.message));
          await page.route("**/*",route=>{
            const js=route.request().url().endsWith("/app.js");
            return route.fulfill({body:js?view.script:view.html,contentType:(js?"text/javascript":"text/html")+"; charset=utf-8"});
          });
          await page.goto("https://json.test/");
          for(const [mode,text,want] of cases){
            if(mode.endsWith("-jsonl") && !await page.isVisible("#"+mode))await page.click("#jsonl");
            await page.fill("#source",text);
            const original=await page.inputValue("#source");
            await page.click("#"+mode);
            assert.equal(await page.inputValue("#result"),want);
            assert.equal(await page.inputValue("#source"),original);
            if(mode!=="transpose")assert.ok((await page.textContent("#status")).includes(mode.startsWith("reverse")?String(rows.length):rows.length+" → "+kept.length));
            assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
          }
          await page.fill("#source","[[1],[2,3]]");
          await page.click("#transpose");
          assert.equal(await page.inputValue("#result"),"");
          await page.fill("#source","1\n\n{");
          await page.click("#reverse-jsonl");
          assert.match(await page.textContent("#status"),/JSONL 3/);
          assert.equal(await page.inputValue("#result"),"");
          await page.click("#unique-jsonl");
          assert.match(await page.textContent("#status"),/JSONL 3/);
          assert.equal(await page.inputValue("#result"),"");
          assert.deepEqual(errors,[]);
          await page.close();
          console.log(engine.name(),locale,"行列互換、反轉順序、資料去重與行號檢查通過");
        }
      }finally{await browser.close();}
    }
  })().catch(error=>{console.error(error);process.exitCode=1;});
}
