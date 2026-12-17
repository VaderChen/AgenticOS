"use strict";
// 以同一份原文比對桌面、CLI、轉換流程與兩種 MCP 入口。
const assert=require("node:assert/strict");
const {execFileSync,spawnSync}=require("node:child_process");
const binary=process.argv[2]||"target/debug/agenticos";
const run=(args,input="")=>execFileSync(binary,args,{input,encoding:"utf8",timeout:12000,maxBuffer:32*1024*1024}).trimEnd();
const raw=String.raw`[[],[1, [2,[]]],"[,]", {"a":[[3]],"a":9007199254740993},[[1e999,-0,"\u0061"]], null]`;
const modes={
  flat:String.raw`[1,[2,[]],"[,]",{"a":[[3]],"a":9007199254740993},[1e999,-0,"\u0061"],null]`,
  "flat-deep":String.raw`[1,2,"[,]",{"a":[[3]],"a":9007199254740993},1e999,-0,"\u0061",null]`
};
const invalid=["{}","null","[[1],]","[".repeat(129)+"]".repeat(129)];
const scalar=String.raw`["🎵",1.0,1e99999999999999999999,false,1e-99999999999999999999,"\u0061",-2.50,9007199254740993,null,"a",1e0,-0,9007199254740992,"\ue000",true,0,-1e300,10e-1]`;
const ordered={
  "sort-asc":String.raw`[null,false,true,-1e300,-2.50,-0,0,1e-99999999999999999999,1.0,1e0,10e-1,9007199254740992,9007199254740993,1e99999999999999999999,"\u0061","a","\ue000","🎵"]`,
  "sort-desc":String.raw`["🎵","\ue000","\u0061","a",1e99999999999999999999,9007199254740993,9007199254740992,1.0,1e0,10e-1,1e-99999999999999999999,-0,0,-2.50,-1e300,true,false,null]`
};
const badSort=["[1,{}]","[[2]]","null","[true,]",String.raw`["\ud800"]`];
const cases=Object.entries({...modes,...ordered}).map(([mode,want])=>[mode,want,mode in modes?raw:scalar,mode in modes?invalid:badSort]);
cases.push(
  ["percentiles",'{"count":100,"p50":50,"p90":90,"p95":95,"p99":99}',
    JSON.stringify(Array.from({length:100},(_,i)=>100-i)),["[]","[null]",'[2,"1"]',"[false]","[{}]","[[1]]","{}","[2,]"]],
  ["percentiles",'{"count":3,"p50":9007199254740993,"p90":1e99999999999999999999,"p95":1e99999999999999999999,"p99":1e99999999999999999999}',
    "[1e99999999999999999999,9007199254740993,9007199254740992]",[]],
  ["percentiles",'{"count":4,"p50":-0,"p90":1.00,"p95":1.00,"p99":1.00}',"[-0,0,1.00,-2]",[]],
  ["percentiles",'{"count":1,"p50":1.50,"p90":1.50,"p95":1.50,"p99":1.50}',"[1.50]",[]],
  ["argsort-asc","[8,3,14,16,6,11,15,4,1,10,17,12,7,2,5,9,13,0]",scalar,badSort],
  ["argsort-desc","[0,13,5,9,2,7,12,1,10,17,4,11,15,6,16,14,3,8]",scalar,badSort],
  ["argsort-asc","[]","[]",[]],
  ["argsort-desc","[1,0,2]","[1,2,1.00]",[]],
  ["number-range",'{"count":5,"min":-0,"min_index":2,"max":9007199254740993,"max_index":1}',
    '[9007199254740992,9007199254740993,-0,0,9007199254740993.0]',["[]","[1,null]",'[2,"1"]',"[false]","[{}]","[[1]]","{}","[2,]"]],
  ["number-range",'{"count":3,"min":-1e99999999999999999999,"min_index":1,"max":1e-99999999999999999999,"max_index":0}',
    '[1e-99999999999999999999,-1e99999999999999999999,-2]',[]],
  ["number-range",'{"count":1,"min":1.00,"min_index":0,"max":1.00,"max_index":0}',"[1.00]",[]]
);
const view=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="development.json").package).view;
const digest=require("node:crypto").createHash("sha256").update(JSON.stringify(view)).digest("hex");
const updates=require("node:fs").readFileSync("apps/bundled-view-updates.tsv","utf8").split("\n").filter(r=>r.startsWith("development.json\t"));
assert(updates.length && updates.every(row=>row.split("\t")[2]===digest));
if(!process.argv.includes("--gui")){
  for(const query of ["JSON 百分位數","JSON percentiles","JSON パーセンタイル","JSON 백분위수","JSON 排序索引","JSON argsort","JSON ソートのインデックス","JSON 정렬 인덱스","JSON 數值範圍","JSON array min max","JSON 配列の最大値と最小値","JSON 배열 최댓값 최솟값","JSON 陣列排序","sort JSON array","JSON 配列の並べ替え","JSON 배열 정렬","展平 JSON 陣列","flatten JSON arrays","JSON 配列を平坦化","JSON 배열 평탄화"]){
    const top=JSON.parse(run(["--find-tools",query,"--limit","1","--json"])).matches[0].tool;
    assert.equal(top.name,"json_tools",query);
    for(const [key] of cases)assert(top.parameters.properties.mode.enum.includes(key));
  }
  for(const [mode,want,raw,invalid] of cases){
    assert.equal(run(["--json-tools",mode],raw),want);
    assert.equal(run(["--transform",JSON.stringify([{op:"json",mode}])],raw),want);
    for(const input of invalid){
      const bad=spawnSync(binary,["--json-tools",mode],{input,encoding:"utf8"});
      assert(bad.status>0 && !bad.stdout);
    }
    for(const deferred of [false,true]){
      const target={name:"json_tools",arguments:{mode,text:raw}};
      const params=deferred?{name:"agenticos.call",arguments:target}:target;
      const wire=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},
        {method:"notifications/initialized"},{id:2,method:"tools/call",params}]
        .map(m=>JSON.stringify({jsonrpc:"2.0",...m})+"\n").join("");
      const result=JSON.parse(run(["--mcp","--allow","json_tools",...(deferred?["--defer-tools"]:[])],wire).split("\n").at(-1)).result;
      assert.equal(result.structuredContent.text,want);
    }
  }
  console.log("四語搜尋、CLI、轉換流程、直接與按需 MCP 通過");
}
async function gui(){
  const {chromium,webkit}=require("playwright");
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch(engine===webkit && process.env.WEBKIT_BIN?{executablePath:process.env.WEBKIT_BIN}:{});
    try{
      for(const locale of ["zh-TW","en","ja","ko"]){
        const page=await browser.newPage({locale,viewport:{width:360,height:650}});
        const errors=[];
        page.on("pageerror",e=>errors.push(e.message));
        await page.setContent(view.html.replace('<script defer src="/app.js"></script>',""));
        await page.addScriptTag({content:view.script});
        assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        for(const [mode,want,raw,invalid] of cases){
          await page.fill("#source",raw);
          await page.selectOption("#array-depth",mode);
          assert.equal(await page.inputValue("#result"),want);
          assert.equal(await page.inputValue("#source"),raw);
          for(const value of invalid){
            await page.fill("#source",value);
            await page.selectOption("#array-depth",mode);
            assert.equal(await page.inputValue("#result"),"");
            assert(await page.isDisabled("#copy"));
          }
        }
        assert.deepEqual(errors,[]);
        await page.close();
      }
      console.log(engine.name(),"四語窄視窗通過");
    }finally{await browser.close();}
  }
}
if(!process.argv.includes("--cli"))gui().catch(error=>{console.error(error);process.exitCode=1;});
