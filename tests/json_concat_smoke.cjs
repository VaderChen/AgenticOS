"use strict";
// 同一批資料核對桌面、原生命令、MCP 與按需調用。數字以原文比較。
const assert=require("node:assert/strict");
const {execFileSync,spawnSync}=require("node:child_process");
const fs=require("node:fs");
const binary=process.argv[2];
const run=(args,input="")=>execFileSync(binary,args,{input,encoding:"utf8",maxBuffer:16*1024*1024});
const cases=[
  ["[ 9007199254740993, 1e999 ]",'[1e999,["甲"],null]','[9007199254740993,1e999,1e999,["甲"],null]'],
  ["[ ]","[]","[]"],["[false]","[]","[false]"],["[]",'[ " x " ]','[" x "]'],
  ['[{"id":1,"id":2}]','["],["]','[{"id":1,"id":2},"],["]'],
  ["{}","[]"],["[]","true"],["[]","[1,]"],["[1] []","[]"]
];
const zipCases=[
  ['["代號","價格"]','[9007199254740993,1e999]','[["代號",9007199254740993],["價格",1e999]]'],
  ['[{"a":1,"a":2},[],null]','[false,1.0,1.0]','[[{"a":1,"a":2},false],[[],1.0],[null,1.0]]'],
  ["[]","[]","[]"],["[]","[1]"],["[1,2]","[0]"],["{}","[]"],["[1]","[2,]"],
  ["[".repeat(128)+"0"+"]".repeat(128),"[1]"]
];
const leftSet='[{"b":2,"a":1},null,null,9007199254740993,1.0,[3],false]';
const rightSet='[1,{"a":1,"b":2},[3],true,1,true,9007199254740992]';
const sets={
  intersection:'[{"b":2,"a":1},[3]]',
  difference:'[null,9007199254740993,1.0,false]',
  union:'[{"b":2,"a":1},null,9007199254740993,1.0,[3],false,1,true,9007199254740992]',
  "symmetric-difference":'[null,9007199254740993,1.0,false,1,true,9007199254740992]'
};
const op={op:"json_concat",pointer:"/a",right:{pointer:"/b"}};
function cli(){
  const tmp=fs.mkdtempSync(require("node:path").join(require("node:os").tmpdir(),"concat-"));
  try{
    for(const [text,right,want] of zipCases){
      const path=tmp+"/zip";
      fs.writeFileSync(path,right);
      const proc=spawnSync(binary,["--json-tools","zip","-",path],{input:text,encoding:"utf8"});
      assert.equal(proc.status===0,!!want,proc.stderr);
      assert.equal(proc.stdout.trimEnd(),want||"");
      if(!want)continue;
      assert.equal(run(["--transform",JSON.stringify([{...op,op:"json_zip"}])],JSON.stringify({a:text,b:right})).trimEnd(),want);
      assert.equal(JSON.parse(run(["--local-tool","json_zip",JSON.stringify({text,right})])).text,want);
      for(const deferred of [false,true]){
        const call={name:"json_zip",arguments:{text,right}};
        const params=deferred?{name:"agenticos.call",arguments:{...call,steps:[{op:"json_zip",pointer:"/text",right:{pointer:"/text"}}]}}:call;
        const input=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},
          {method:"notifications/initialized"},{id:2,method:"tools/call",params}]
          .map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n";
        const reply=JSON.parse(run(["--mcp","--allow","json_zip",...(deferred?["--defer-tools"]:[])],input).trim().split("\n").pop());
        const expected=deferred?run(["--transform",JSON.stringify([{...op,op:"json_zip"}])],JSON.stringify({a:want,b:want})).trimEnd():want;
        assert.equal(reply.result.structuredContent?.text,expected,JSON.stringify(reply));
      }
    }
    for(const [mode,want] of Object.entries(sets)){
      const path=tmp+"/right";
      fs.writeFileSync(path,rightSet);
      assert.equal(run(["--json-tools",mode,"-",path],leftSet).trimEnd(),want);
      const step={...op,op:"json_set",mode};
      assert.equal(run(["--transform",JSON.stringify([step])],JSON.stringify({a:leftSet,b:rightSet})).trimEnd(),want);
      const args={text:leftSet,right:rightSet,mode};
      assert.equal(JSON.parse(run(["--local-tool","json_set",JSON.stringify(args)])).text,want);
      for(const deferred of [false,true]){
        const call={name:"json_set",arguments:args};
        const params=deferred?{name:"agenticos.call",arguments:{...call,steps:[
          {op:"json_set",pointer:"/text",right:{pointer:"/text"},mode:"intersection"}
        ]}}:call;
        const msgs=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},
          {method:"notifications/initialized"},{id:2,method:"tools/call",params}];
        const input=msgs.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n";
        const reply=JSON.parse(run(["--mcp","--allow","json_set",...(deferred?["--defer-tools"]:[])],input).trim().split("\n").pop());
        assert.equal(reply.result.structuredContent?.text,want,JSON.stringify(reply));
      }
      assert.equal(spawnSync(binary,["--json-tools",mode,"-",path],{input:"{}"}).status,1);
    }
    for(const term of ["JSON 陣列交集","JSON array union","JSON 配列の差集合","JSON 배열 교집합"]){
      assert.equal(JSON.parse(run(["--find-tools",term,"--json"])).matches[0].tool.name,"json_set",term);
    }
    for(const [text,right,want] of cases){
      const path=tmp+"/left";
      fs.writeFileSync(path,text);
      for(const [args,input] of [
        [["--json-tools","concat",path,"-"],right],
        [["--transform",JSON.stringify([op])],JSON.stringify({a:text,b:right})]
      ]){
        const p=spawnSync(binary,args,{input,encoding:"utf8"});
        assert.equal(p.status===0,!!want,p.stderr);
        assert.equal(p.stdout.trimEnd(),want||"");
      }
    }
  }finally{fs.rmSync(tmp,{recursive:true});}
  const page='[{"id":1},{"id":2}]';
  for(const deferred of [false,true]){
    const params=deferred?{name:"agenticos.call",arguments:{
      name:"json_concat",arguments:{text:page,right:"[]"},
      steps:[{op:"json_concat",pointer:"/text",right:{pointer:"/text"}},{op:"pluck",pointer:"/id"}]
    }}:{name:"json_concat",arguments:{text:page,right:page}};
    const messages=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},
      {method:"notifications/initialized"},{id:2,method:"tools/list"},{id:3,method:"tools/call",params}];
    const data=messages.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n";
    const [,list,reply]=run(["--mcp","--allow","json_concat",...(deferred?["--defer-tools"]:[])],data).trim().split("\n").map(JSON.parse);
    if(deferred)assert(list.result.tools.find(x=>x.name==="agenticos.call").inputSchema.properties.steps.items.properties.op.enum.includes("json_concat"));
    assert(!reply.result.isError,JSON.stringify(reply));
    assert.equal(reply.result.structuredContent.text,deferred?"[1,2,1,2]":JSON.stringify([...JSON.parse(page),...JSON.parse(page)]));
  }
  for(const term of ["串接 JSON 陣列","append JSON arrays","JSON 配列の連結","JSON 배열 이어 붙이기"]){
    assert.equal(JSON.parse(run(["--find-tools",term,"--json"])).matches[0].tool.name,"json_concat",term);
  }
  console.log("CLI、資料流程、直接及按需 MCP、四語探索通過");
}
async function gui(){
  const {webkit,chromium}=require("playwright");
  const pkg=JSON.parse(run(["--bundled-apps-json"])).find(x=>x.id==="development.json");
  const view=JSON.parse(pkg.package).view;
  const digest=require("node:crypto").createHash("sha256").update(JSON.stringify(view)).digest("hex");
  const rows=fs.readFileSync("apps/bundled-view-updates.tsv","utf8").split("\n").filter(x=>x.startsWith("development.json\t"));
  assert(rows.length && rows.every(x=>x.endsWith(digest)));
  for(const engine of [webkit,chromium]){
    const browser=await engine.launch();
    try{
      for(const [locale,width] of [["zh-TW",840],["en",320],["ja",375],["ko",640]]){
        const page=await browser.newPage({locale,viewport:{width,height:700}});
        page.setDefaultTimeout(4000);
        await page.setContent(view.html.replace('<script defer src="/app.js"></script>',""));
        await page.addScriptTag({content:view.script});
        await page.click("#compare");
        await page.fill("#target","{}");
        await page.selectOption("#direction","concat");
        for(const [left,right,want] of cases){
          await page.fill("#source",left);
          await page.fill("#target",right);
          await page.press("#target","Control+Enter");
          assert.equal(await page.inputValue("#result"),want||"");
          assert.equal(await page.isDisabled("#copy"),!want);
        }
        await page.selectOption("#direction","zip");
        for(const [left,right,want] of zipCases){
          await page.fill("#source",left);
          await page.fill("#target",right);
          await page.press("#target","Control+Enter");
          assert.equal(await page.inputValue("#result"),want||"");
          assert.equal(await page.isDisabled("#copy"),!want);
        }
        await page.fill("#source",leftSet);
        await page.fill("#target",rightSet);
        for(const [mode,want] of Object.entries(sets)){
          await page.selectOption("#direction",mode);
          assert.equal(await page.inputValue("#target"),rightSet);
          await page.click("#generate");
          assert.equal(await page.inputValue("#result"),want);
          assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        }
        await page.fill("#target","{}");
        await page.click("#generate");
        assert(await page.isDisabled("#copy"));
        await page.fill("#target","[]");
        await page.selectOption("#direction","intersection");
        await page.press("#target","Control+Enter");
        assert.equal(await page.inputValue("#result"),"[]");
        await page.selectOption("#direction","diff");
        assert.equal(await page.inputValue("#target"),"{}");
        for(const [mode,right,want] of [["diff","{}","[]"],["merge",'{"id":2}','{"id":2}'],["apply","[]","{}"]]){
          await page.selectOption("#direction",mode);
          await page.fill("#source","{}");
          await page.fill("#target",right);
          await page.click("#generate");
          assert.deepEqual(JSON.parse(await page.inputValue("#result")),JSON.parse(want));
        }
        await page.close();
        console.log(engine.name(),locale,width,"配對、串接與草稿切換通過");
      }
    }finally{await browser.close();}
  }
}
if(process.argv.includes("--gui"))gui().catch(e=>{console.error(e);process.exitCode=1;});
else cli();
