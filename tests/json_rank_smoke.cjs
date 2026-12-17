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
// WebView、CLI、產生的轉換步驟和 MCP 必須保留相同的原始記錄與穩定順序。
const rows=['{"a/b":1,"i":1}','{"a/b":"1.00","i":2}','{"a/b":9007199254740993.001,"raw":1e999}','{"a/b":-2}'];
const grouped='{"items":[{"team":"甲","n":3},{"team":1,"n":5}]}\n{"items":[{"team":"1","n":6},{"team":"\\u7532","n":8},{"team":1,"n":"5.0"}]}';
const inputs=[
  ["jsonl","","/ms","desc",1,'{"部門":"設計","ms":3}\n{"部門":"工程","ms":12}\n{"部門":"設計","ms":9}\n{"部門":"工程","ms":5}','[{"部門":"設計","ms":9},{"部門":"工程","ms":12}]',"/部門"],
  ["jsonl","/items","/n","desc",1,grouped,'[{"team":"\\u7532","n":8},{"team":1,"n":5},{"team":"1","n":6}]',"/team"],
  ["array","","","text-asc",1,'["b","a","b"]','["b","a"]',""],
  ["array","","/a~1b","desc",3,"["+rows.join(",")+"]","["+[rows[2],rows[0],rows[1]].join(",")+"]"],
  ["jsonl","/rows","/a~1b","asc",2,'{"rows":['+rows.slice(0,2).join(",")+']}\n\n{"rows":['+rows.slice(2).join(",")+']}',"["+rows[3]+","+rows[0]+"]"],
  ["array","","","text-asc",3,'["😀","甲","\uE000","乙"]','["乙","甲","\uE000"]'],
  ["jsonl","","","text-desc",2,'"A"\n"Z"\n"甲"','["甲","Z"]'],
  ["array","","","asc",5,'[-0,"+.1",-1.23,"-1.2301","-0.00"]','["-1.2301",-1.23,-0,"-0.00","+.1"]']
];
const tools=invoke(["--find-tools","app:development.json JSON 排名","--limit","1","--json"]);
assert.equal(JSON.parse(tools).matches[0].tool.name,"json_rank");
for(const [from,rows_pointer,pointer,order,limit,text,want,group_pointer] of inputs){
  const flags=["--json-tools",from==="array"?"rank":"rank-jsonl",order,String(limit),pointer];
  if(group_pointer!==undefined)flags.push("--group",group_pointer);
  if(rows_pointer)flags.push("--rows",rows_pointer);
  assert.equal(invoke(flags,text),want);
  const name=group_pointer===undefined?"json_rank":"json_rank_grouped";
  const args={from,rows_pointer,pointer,group_pointer,order,limit:String(limit),text};
  const messages=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},
    {method:"notifications/initialized"},{id:2,method:"tools/call",params:{name,arguments:args}}];
  const reply=invoke(["--mcp","--allow",name],messages.map(m=>JSON.stringify({jsonrpc:"2.0",...m})+"\n").join(""));
  assert.equal(JSON.parse(reply.split("\n").at(-1)).result.structuredContent.text,want);
}
async function check(engine){
  const browser=await engine.launch(engine===webkit && process.env.WEBKIT_BIN?{executablePath:process.env.WEBKIT_BIN}:{});
  try {
    for(const [locale,width] of [["zh-TW",820],["en",360],["ja",620],["ko",360]]){
      const page=await browser.newPage({locale,viewport:{width,height:710}});
      page.setDefaultTimeout(3500);
      const errors=[];
      page.on("pageerror",e=>errors.push(e.message));
      await page.route("**/*",route=>{
        const js=route.request().url()==="https://json.test/app.js";
        return route.fulfill({body:js?view.script:view.html,contentType:(js?"text/javascript":"text/html")+"; charset=utf-8"});
      });
      await page.goto("https://json.test/");
      await page.click("#batch");
      await page.check("#group-count");
      await page.selectOption("#shape","rank");
      assert(await page.isHidden("#fields"));
      assert(await page.isVisible("#rank-limit"));
      assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      for(const [from,path,pointer,order,limit,text,want,group_pointer] of inputs){
        await page.locator("#rank-group").setChecked(group_pointer!==undefined);
        if(group_pointer!==undefined)await page.fill("#rank-group-pointer",group_pointer);
        assert.equal(await page.isVisible("#rank-group-pointer"),group_pointer!==undefined);
        await page.selectOption("#format",from);
        await page.fill("#rows-pointer",path);
        await page.fill("#column",pointer);
        await page.selectOption("#rank-order",order);
        await page.fill("#rank-limit",String(limit));
        await page.fill("#source",text);
        await page.click("#project");
        assert.equal(await page.inputValue("#result"),want);
        assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        if(locale==="zh-TW"&&group_pointer==="/部門"&&process.env.SHOT&&engine===chromium)
          await page.screenshot({path:process.env.SHOT});
        if(locale==="zh-TW"){
          await page.click("#steps");
          const steps=await page.inputValue("#result");
          assert.equal(invoke(["--transform",steps],text),want);
        }
      }
      await page.fill("#rank-limit","1");
      await page.fill("#column","/x");
      for(const bad of ['[{"x":9},{"x":1e5}]','[{"x":9},{}]','[{"x":9,"x":2}]']){
        await page.fill("#source",bad);
        await page.click("#project");
        assert.equal(await page.inputValue("#result"),"");
        assert.notEqual(spawnSync(binary,["--json-tools","rank","asc","1","/x"],{input:bad}).status,0);
      }
      await page.check("#rank-group");
      await page.fill("#rank-group-pointer","/team");
      for(const bad of ['[{"x":2}]','[{"x":2,"team":{}}]','[{"team":1,"x":3,"team":2}]']){
        await page.fill("#source",bad);
        await page.click("#project");
        assert.equal(await page.inputValue("#result"),"");
      }
      await page.fill("#rank-limit","0");
      await page.selectOption("#shape",{index:1});
      assert(await page.isDisabled("#rank-limit"));
      await page.fill("#source",'[{"x":9}]');
      await page.click("#project");
      assert.equal(await page.inputValue("#result"),"[9]");
      assert.deepEqual(errors,[]);
      await page.close();
      console.log(engine.name(),locale,"排名與模式切換通過");
    }
  }finally{await browser.close();}
}
(async()=>{for(const engine of [chromium,webkit])await check(engine);})().catch(e=>{console.error(e);process.exitCode=1;});
