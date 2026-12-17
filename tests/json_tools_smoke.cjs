"use strict";
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const {spawnSync} = require("node:child_process");
const {chromium, webkit} = require("playwright");
const root = path.join(__dirname, "../apps/json-tools");
const raw = String.raw`{"x":9007199254740993,"x":["日文,[]","\\\"",1.20e+50,{},[]],"__proto__":null}`;
const pretty = String.raw`{
  "x": 9007199254740993,
  "x": [
    "日文,[]",
    "\\\"",
    1.20e+50,
    {},
    []
  ],
  "__proto__": null
}`;
const doc = String.raw`{"a/b":{"~":[9007199254740993,"a\u002fb",{"k": 1e9999}]},"":true,"__proto__":null,"a":1,"\u0061":2}`;
const selections = [
  ["",doc],["/", "true"],["/__proto__","null"],["/a~1b/~0/0","9007199254740993"],
  ["/a~1b/~0/1",String.raw`"a\u002fb"`],["/a~1b/~0/2",'{"k": 1e9999}'],
  ["/a~1b/~0/2/k","1e9999"],["/a"],["/missing"],["/~2"],["bad"],
  ["/a~1b/~0/01"],["/a~1b/~0/3"],["/a~1b/~0/1/k"],["/".repeat(33)],["/"+"文".repeat(86)]
];
const keyCases = [
  ["",'["a/b","","__proto__","a","a"]'], ["/a~1b",'["~"]'],
  ["/a~1b/~0","[0,1,2]"], ["/a~1b/~0/2",'["k"]'],
  ["/a"], ["/"], ["/a~1b/~0/01"], ["/missing"]
];
const records=[raw,'[1,2,{"rows":[]}]',String.raw`"a,[]\n\""`,"true","null","1e9999"];
const lines=records.join("\n"), array="["+records.join(",")+"]";
const unsorted = String.raw`{"z":[{"b":1e9999,"a":-0},null,{}],"a":9007199254740993,"\u0061":1.00,"":0,"😀":2}`;
const sorted = String.raw`{
  "a": 9007199254740993,
  "\u0061": 1.00,
  "z": [
    {
      "a": -0,
      "b": 1e9999
    },
    null,
    {}
  ],
  "😀": 2,
  "": 0
}`;
const patches=[
  ['{"a/b":{"~":[1,2,3]}}','{"a/b":{"~":[9007199254740993]},"":1e9999}',
   '[{"op":"add","path":"/","value":1e9999},\n{"op":"replace","path":"/a~1b/~0/0","value":9007199254740993},\n{"op":"remove","path":"/a~1b/~0/2"},\n{"op":"remove","path":"/a~1b/~0/1"}]'],
  ['{"b":true,"a":"\\u0061"}','{"a":"a","b":true}','[]'],
  ['null','{"z":2,"a":-0}','[{"op":"replace","path":"","value":{"a":-0,"z":2}}]'],
  ['[]','[null]','[{"op":"add","path":"/0","value":null}]'],
  ['{}','{"__proto__":0}','[{"op":"add","path":"/__proto__","value":0}]'],
  ['{}','[{"a":1,"\\u0061":2}]'],['null','[1,]']
];
const applications=[
  ['{"a":1.0,"b":[true,null,"中"]}','[{"op":"test","path":"","value":{"b":[true,null,"\\u4e2d"],"a":10e-1}}]','{"a":1.0,"b":[true,null,"中"]}'],
  ['-0','[{"op":"test","path":"","value":0e1234}]','-0'],
  ['1e100000000000000000000','[{"op":"test","path":"","value":10e99999999999999999999}]','1e100000000000000000000'],
  ['0.003','[{"op":"test","path":"","value":30e-4}]','0.003'],
  ['[1]','[{"op":"replace","path":"/0","value":2},{"op":"test","path":"/0","value":2}]','[2]'],
  ['9007199254740993','[{"op":"test","path":"","value":9007199254740992}]'],
  ['-1','[{"op":"test","path":"","value":1}]'],
  ['{"a":1}','[{"op":"replace","path":"/a","value":2},{"op":"test","path":"/a","value":1}]'],
  ['{}','[{"op":"test","path":"/absent","value":null}]'],
  ['[]','[{"op":"test","path":"","value":{}}]'],
  ['[1,2]','[{"op":"test","path":"","value":[2,1]}]'],
  ['null','[{"op":"test","path":""}]'],
  ['true','[{"op":"test","path":"","value":1}]'],
  ['"1"','[{"op":"test","path":"","value":1}]'],
  ['[1,2,3,4]','[{"op":"move","from":"/1","path":"/3"}]','[1,3,4,2]'],
  ['[1,2]','[{"op":"move","from":"/0","path":"/-"}]','[2,1]'],
  ['{"a/b":{"~":1e9999}}','[{"op":"move","from":"/a~1b/~0","path":"/a~1bc"}]','{"a/b":{},"a/bc":1e9999}'],
  ['{"x":[9007199254740993]}','[{"op":"copy","from":"/x","path":"/y"},{"op":"replace","path":"/x/0","value":0}]','{"x":[0],"y":[9007199254740993]}'],
  ['{"a":1}','[{"op":"copy","from":"","path":"/__proto__"}]','{"__proto__":{"a":1},"a":1}'],
  ['{"x":true}','[{"op":"move","from":"/x","path":""}]','true'],
  ['[1]','[{"op":"copy","from":"/0","path":"/0"}]','[1,1]'],
  ['null','[{"op":"move","from":"","path":""}]','null'],
  ['{}','[{"op":"move","from":"/absent","path":"/absent"}]'],
  ['{}','[{"op":"move","from":"","path":"/child"}]'],
  ['{"a":{}}','[{"op":"move","from":"/a","path":"/a/b"}]'],
  ['[1]','[{"op":"move","from":"/0","path":"/1"}]'],
  ['[1]','[{"op":"copy","from":"/-","path":"/-"}]'],
  ['[1]','[{"op":"copy","path":"/-"}]'],
  ['{"x":1}','[{"op":"move","from":"/x","path":"/missing/key"}]'],
  ['{}','[{"op":"copy","from":"/~3","path":"/target"}]'],
  ['[]',JSON.stringify(Array(20).fill({op:"copy",from:"",path:"/-"}))],

  [patches[0][0],patches[0][2],'{"":1e9999,"a/b":{"~":[9007199254740993]}}'],
  ['null',patches[2][2],'{"a":-0,"z":2}'],
  ['{}',patches[4][2],'{"__proto__":0}'],
  ['[1,3]','[{"op":"add","path":"/1","value":2},{"op":"add","path":"/-","value":4}]','[1,2,3,4]'],
  ['{"a":1}','[{"op":"add","path":"/a","value":null}]','{"a":null}'],
  ['[]','[{"op":"add","path":"/-","value":0},{"op":"remove","path":"/1"}]'],
  ['[1]','[{"op":"remove","path":"/00"}]'],
  ['{}','[{"op":"add","path":"/~3","value":0}]'],
  ['{}','[{"op":"add","path":"/a/b","value":1}]'],
  ['{}','[{"op":"add","path":"/a","value":1,"value":2}]'],
  ['{}','[{"op":"remove","path":""}]'],
  ['{}','[{"op":"add","path":"/x"}]'],
  ['{"a":1,"a":2}','[]']
];
const merges=[
  ['{"a":{"x":1,"y":2},"b":-0}','{"a":{"x":null,"z":1e9999},"missing":null}','{"a":{"y":2,"z":1e9999},"b":-0}'],
  ['{"a":1}','{"a":{"x":null},"__proto__":{"v":9007199254740993}}','{"__proto__":{"v":9007199254740993},"a":{}}'],
  ['[1,2]','{"a":null}','{}'],
  ['{"a":1}','[null,{"b":null}]','[null,{"b":null}]'],
  ['{"a":1}','null','null'],
  ['{"a":1}','{"a":"null"}','{"a":"null"}'],
  ['{"x":0,"x":1}','null'],
  ['{}','{"x":1,"\\u0078":2}'],
  ['{}','{"x":']
];
const repeated=String.raw`{"😀":0,"a/b":[{"~":1,"~":2}],"😀":3,
 "😀":4,"":1,"":2,"a":1,"\u0061":2}`;
const logInput='\r\n{"id":1,"id":[false,null]}\r\n \t\n"private"\n1e999';
const logReports=[
  ["duplicates-jsonl",'[\n{"pointer":"/id","first_line":2,"first_column":2,"line":2,"column":9}\n]'],
  ["flatten-jsonl",`[
{"line":2,"pointer":"/id","value":1},
{"line":2,"pointer":"/id/0","value":false},
{"line":2,"pointer":"/id/1","value":null},
{"line":4,"pointer":"","value":"private"},
{"line":5,"pointer":"","value":1e999}
]`]
];
const logSummary=JSON.stringify({arrays:1,booleans:1,keys:2,max_depth:2,nulls:1,numbers:2,objects:1,records:3,strings:1,values:7});
const summary=JSON.stringify({arrays:2,booleans:1,keys:5,max_depth:4,nulls:1,numbers:2,objects:3,strings:1,values:10});
const flattenSource=String.raw`{"a/b":{"~":[9007199254740993,{},[ ],null]},"":true,"a":1e9999,"\u0061":"\u0041"}`;
const paths=String.raw`[
{"pointer":"/a~1b/~0/0","value":9007199254740993},
{"pointer":"/a~1b/~0/1","value":{}},
{"pointer":"/a~1b/~0/2","value":[]},
{"pointer":"/a~1b/~0/3","value":null},
{"pointer":"/","value":true},
{"pointer":"/a","value":1e9999},
{"pointer":"/a","value":"\u0041"}
]`;
const duplicateRows=[
  {pointer:"/a~1b/0/~0",first_line:1,first_column:16,line:1,column:22},
  {pointer:"/😀",first_line:1,first_column:2,line:1,column:30},
  {pointer:"/😀",first_line:1,first_column:2,line:2,column:2},
  {pointer:"/",first_line:2,first_column:8,line:2,column:13},
  {pointer:"/a",first_line:2,first_column:18,line:2,column:24}
];
const duplicateOutput="[\n"+duplicateRows.map(row=>JSON.stringify(row)).join(",\n")+"\n]";
const searchDoc=String.raw`{"a/b":[{"id": {"id":1e9999},"\u0069d":9007199254740993}],"":"空","ID":false}`;
const searchResult=`[
{"pointer":"/a~1b/0/id","value":{"id":1e9999}},
{"pointer":"/a~1b/0/id/id","value":1e9999},
{"pointer":"/a~1b/0/id","value":9007199254740993}
]`;
const binary = process.argv[2];
const view = {html:fs.readFileSync(path.join(root,"index.html"),"utf8"),script:fs.readFileSync(path.join(root,"tools.js"),"utf8")};
const digest=require("node:crypto").createHash("sha256").update(JSON.stringify({type:"web",...view})).digest("hex");
const upgrades=fs.readFileSync(path.join(root,"../bundled-view-updates.tsv"),"utf8").split("\n").filter(row=>row.startsWith("development.json\t"));
assert.ok(upgrades.length);
for(const row of upgrades)assert.equal(row.split("\t")[2],digest);
if (binary) {
  const searchArgs={text:searchDoc,key:"id"};
  for(const args of [["--json-tools","find-key","id"],["--transform",JSON.stringify([{op:"json_find_key",key:"id"}])]]){
    const run=spawnSync(binary,args,{input:searchDoc,encoding:"utf8"});
    assert.equal(run.status,0,run.stderr);
    assert.equal(run.stdout.trimEnd(),searchResult);
  }
  const searchCalls=[
    {id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},
    {method:"notifications/initialized"},
    {id:2,method:"tools/call",params:{name:"json_find_key",arguments:searchArgs}}
  ].map(row=>JSON.stringify({jsonrpc:"2.0",...row})).join("\n")+"\n";
  const response=spawnSync(binary,["--mcp","--allow","json_find_key"],{input:searchCalls,encoding:"utf8"});
  assert.equal(response.status,0,response.stderr);
  const searchReply=JSON.parse(response.stdout.trimEnd().split("\n").at(-1));
  assert.deepEqual(searchReply.result.structuredContent,{text:searchResult},response.stdout);
  const tools=spawnSync(binary,["--find-tools","app:development.json","--json","--offset","6","--limit","2"],{encoding:"utf8"});
  assert.deepEqual(JSON.parse(tools.stdout).matches.map(t=>t.tool.name),["json_merge","json_find_key"]);
  const tmp=fs.mkdtempSync(path.join(require("node:os").tmpdir(),"json-patch-"));
  try {
    const dest=path.join(tmp,"target.json");
    for (const [before,after,want] of patches) {
      fs.writeFileSync(dest,after);
      const cli=spawnSync(binary,["--json-tools","patch","-",dest],{input:before,encoding:"utf8"});
      const local=spawnSync(binary,["--local-tool","json_patch",JSON.stringify({before,after})],{encoding:"utf8"});
      assert.equal(cli.status===0,want!==undefined,cli.stderr);
      assert.equal(local.status===0,want!==undefined,local.stderr);
      assert.equal(cli.stdout.trimEnd(),want??"");
      if (want) assert.deepEqual(JSON.parse(local.stdout),{count:JSON.parse(want).length,text:want});
    }
    for (const [text,patch,want] of merges) {
      fs.writeFileSync(dest,text);
      const cli=spawnSync(binary,["--json-tools","merge",dest,"-"],{input:patch,encoding:"utf8"});
      assert.equal(cli.status===0,want!==undefined,cli.stderr);
      assert.equal(cli.stdout.trimEnd(),want??"");
      assert.equal(fs.readFileSync(dest,"utf8"),text);
    }
    for (const [text,patch,want] of applications) {
      fs.writeFileSync(dest,patch);
      const cli=spawnSync(binary,["--json-tools","apply","-",dest],{input:text,encoding:"utf8"});
      assert.equal(cli.status===0,want!==undefined,cli.stderr);
      assert.equal(cli.stdout.trimEnd(),want??"");
    }
  } finally {fs.rmSync(tmp,{recursive:true});}
  const requests=[
    {id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},
    {method:"notifications/initialized"},
    ...logReports.map(([mode],i)=>({id:95+i,method:"tools/call",params:{name:"json_tools",arguments:{mode,text:logInput}}})),
    {id:94,method:"tools/call",params:{name:"json_tools",arguments:{mode:"summary-jsonl",text:logInput}}},
    {id:93,method:"tools/call",params:{name:"json_tools",arguments:{mode:"summary",text:flattenSource}}},
    {id:92,method:"tools/call",params:{name:"json_tools",arguments:{mode:"flatten",text:flattenSource}}},
    {id:91,method:"tools/call",params:{name:"json_tools",arguments:{mode:"duplicates",text:repeated}}},
    {id:90,method:"tools/call",params:{name:"json_apply",arguments:{text:'{"v":0}',
      patch:'[{"op":"replace","path":"/v","value":"discard_me"},{"op":"test","path":"/v","value":0}]'}}},
    ...merges.map(([text,patch],i)=>({id:i+200,method:"tools/call",params:{name:"json_merge",arguments:{text,patch}}})),
    ...applications.filter(x=>x[2]).map(([text,patch],i)=>({id:i+100,method:"tools/call",params:{name:"json_apply",arguments:{text,patch}}})),
    ...patches.filter(x=>x[2]).map(([before,after],i)=>({id:i+2,method:"tools/call",params:{name:"json_patch",arguments:{before,after}}}))
  ];
  const mcp=spawnSync(binary,["--mcp","--allow","json_patch,json_apply,json_merge,json_tools"],{
    encoding:"utf8",input:requests.map(req=>JSON.stringify({jsonrpc:"2.0",...req})+"\n").join(""),timeout:15000
  });
  assert.equal(mcp.status,0,mcp.stderr);
  const messages=mcp.stdout.trim().split("\n").map(line=>JSON.parse(line));
  logReports.forEach(([,want],i)=>assert.equal(messages.find(m=>m.id===95+i).result.structuredContent.text,want));
  assert.equal(messages.find(m=>m.id===94).result.structuredContent.text,logSummary);
  assert.equal(messages.find(m=>m.id===93).result.structuredContent.text,summary);
  merges.forEach(([, ,want],i)=>{
    const reply=messages.find(m=>m.id===i+200).result;
    if (want) assert.deepEqual(reply.structuredContent,{text:want});
    else assert.ok(reply.isError && !reply.structuredContent);
  });
  assert.equal(messages.find(m=>m.id===92).result.structuredContent.text,paths);
  assert.equal(messages.find(m=>m.id===91).result.structuredContent.text,duplicateOutput);
  const failed=messages.find(m=>m.id===90).result;
  assert.ok(failed.isError && !failed.structuredContent);
  assert.match(failed.content[0].text,/第 2 筆操作.*指定值與目前值不符/);
  assert.ok(!JSON.stringify(failed).includes("discard_me"));
  patches.filter(x=>x[2]).forEach(([, ,want],i)=>{
    assert.deepEqual(messages.find(m=>m.id===i+2).result.structuredContent,{text:want,count:JSON.parse(want).length});
  });
  applications.filter(x=>x[2]).forEach(([,patch,want],i)=>{
    assert.deepEqual(messages.find(m=>m.id===i+100).result.structuredContent,{text:want,count:JSON.parse(patch).length});
  });
  for (const [name,terms] of [
    ["json_merge",["合併 JSON 設定檔","JSON Merge Patch","JSON 設定をマージ","JSON 설정 병합"]],
    ["json_apply",["搬移 JSON 欄位","複製 JSON 欄位","copy JSON field","JSON フィールド移動","JSON 필드 복사","套用 JSON Patch","apply JSON Patch","JSON パッチ適用","JSON 패치 적용"]],
    ["json_patch",["產生 JSON Patch","generate JSON Patch","JSON パッチ生成","JSON 패치 생성"]]
  ]) for (const term of terms) {
    const lookup=spawnSync(binary,["--find-tools",term,"--limit","1","--json"],{encoding:"utf8"});
    assert.equal(JSON.parse(lookup.stdout).matches[0].tool.name,name,term);
  }
  const catalog = spawnSync(binary,["--bundled-apps-json"],{encoding:"utf8",maxBuffer:16*1024*1024});
  assert.equal(catalog.status,0,catalog.stderr);
  const item = JSON.parse(catalog.stdout).find(x=>x.id==="development.json");
  assert.equal(item.category,"development");
  assert.deepEqual(JSON.parse(item.package).view,{type:"web",...view});
  for (const query of ["JSONL 重複鍵","JSONL duplicate keys","JSONL 重複キー","JSONL 중복 키","展開 JSONL 路徑","flatten JSONL","JSONL パス展開","JSONL 경로 펼치기","JSONL 摘要","JSONL summary","JSONL 概要","JSONL 요약","JSON 結構摘要","JSON summary","JSON 構造の概要","JSON 구조 요약","展開 JSON 路徑","flatten JSON","JSON パス展開","JSON 경로 펼치기","JSON 重複鍵","duplicate JSON keys","JSON 重複キー","JSON 중복 키","驗證 JSON","JSON 鍵名排序","sort JSON keys","JSON キーを並べ替え","JSON 키 정렬"]) {
    const lookup = spawnSync(binary,["--find-tools",query,"--limit","1","--json"],{encoding:"utf8"});
    const tool = JSON.parse(lookup.stdout).matches[0].tool;
    assert.equal(tool.name,"json_tools",query);
    assert.ok(tool.parameters.properties.mode.enum.includes("sort"));
    assert.ok(tool.parameters.properties.mode.enum.includes("duplicates"));
    assert.ok(tool.parameters.properties.mode.enum.includes("summary-jsonl"));
    for(const [mode] of logReports) assert.ok(tool.parameters.properties.mode.enum.includes(mode));
    assert.ok(tool.parameters.properties.mode.enum.includes("summary"));
    assert.ok(tool.parameters.properties.mode.enum.includes("flatten"));
  }
  for (const term of ["JSON 取值","extract JSON field","JSON 値の抽出","JSON 값 추출"]) {
    const lookup = spawnSync(binary,["--find-tools",term,"--limit","1","--json"],{encoding:"utf8"});
    assert.equal(JSON.parse(lookup.stdout).matches[0].tool.name,"json_pointer",term);
  }
  for (const term of ["列出 JSON 鍵名","list JSON keys","JSON キー一覧","JSON 키 목록"]) {
    const lookup = spawnSync(binary,["--find-tools",term,"--limit","1","--json"],{encoding:"utf8"});
    assert.equal(JSON.parse(lookup.stdout).matches[0].tool.name,"json_keys",term);
  }
  for (const [pointer,want] of keyCases) {
    const r=spawnSync(binary,["--json-tools","keys",pointer],{input:doc,encoding:"utf8"});
    assert.equal(r.status===0,want!==undefined,pointer+r.stderr);
    assert.equal(r.stdout,want===undefined ? "" : want+"\n");
  }
  for (const [pointer,want] of selections) {
    const r = spawnSync(binary,["--json-tools","select",pointer],{input:doc, encoding:"utf8"});
    assert.equal(r.status===0,want!==undefined,pointer+r.stderr);
    assert.equal(r.stdout,want===undefined ? "" : want+"\n");
  }
  const file = spawnSync(binary,["--json-tools","validate",path.join(root,"..","downloads.json")],{encoding:"utf8"});
  assert.equal(file.stdout,"true\n");
  const pipeline=spawnSync(binary,["--transform",'[{"op":"json","mode":"sort"}]'],{input:unsorted,encoding:"utf8"});
  assert.equal(pipeline.status,0,pipeline.stderr);
  assert.equal(pipeline.stdout.trimEnd(),sorted);
  const cli = (mode,input) => spawnSync(binary,["--json-tools",mode],{input,encoding:"utf8"});
  for(const [mode,want] of logReports) {
    const direct=cli(mode,logInput);
    assert.equal(direct.status,0,direct.stderr);
    assert.equal(direct.stdout,want+"\n");
    const step=spawnSync(binary,["--transform",JSON.stringify([{op:"json",mode}])],{input:logInput,encoding:"utf8"});
    assert.equal(step.status,0,step.stderr);
    assert.equal(step.stdout.trimEnd(),want);
  }
  for (const [mode,source,want] of [["summary-jsonl",logInput,logSummary],["summary",flattenSource,summary],["flatten",flattenSource,paths],["duplicates",repeated,duplicateOutput],["pretty",raw,pretty],["compact",pretty,raw],["sort",unsorted,sorted],["sort",sorted,sorted],["validate",raw,"true"]]) {
    const result = cli(mode,source);
    assert.equal(result.status,0,result.stderr);
    assert.equal(result.stdout,want+"\n");
  }
  for (const [mode,source,want] of [
    ["from-jsonl",lines.replaceAll("\n","\r\n \t\n"),array+"\n"],
    ["validate-jsonl",lines,"true\n"],["to-jsonl",array,lines+"\n"],
    ["to-jsonl","[]",""],["from-jsonl","\n","[]\n"]
  ]) {
    const result=cli(mode,source);
    assert.equal(result.status,0,result.stderr);
    assert.equal(result.stdout,want);
  }
  for (const mode of ["from-jsonl","validate-jsonl","summary-jsonl","duplicates-jsonl","flatten-jsonl"]) {
    const result=cli(mode,"1\n\n{}\n[1,]");
    assert.notEqual(result.status,0);
    assert.equal(result.stdout,"");
    assert.match(result.stderr,/第 4 行/);
  }
  for (const text of ["[1,]",'{"x":1} false',"0".repeat(1048577)]) {
    const result = cli("compact",text);
    assert.notEqual(result.status,0);
    assert.equal(result.stdout,"");
  }
}
async function check(engine) {
  const browser = await engine.launch(engine===webkit && process.env.WEBKIT_BIN ? {executablePath:process.env.WEBKIT_BIN} : {});
  try {
    for (const [locale,title,width] of [["zh-TW","JSON 工具",820],["en","JSON Tools",360],["ja","JSON ツール",620],["ko","JSON 도구",360]]) {
      const page = await browser.newPage({locale,viewport:{width,height:650}});
      const errors = [];
      page.on("pageerror",e=>errors.push(e.message));
      await page.route("**/*",route=>{
        const script = route.request().url()==="https://json.test/app.js";
        return route.fulfill({body:script?view.script:view.html,contentType:(script?"text/javascript":"text/html")+"; charset=utf-8"});
      });
      await page.goto("https://json.test/");
      assert.equal(await page.title(),title);
      await page.fill("#source",searchDoc);
      await page.fill("#pointer","/ID");
      await page.selectOption("#lookup","key");
      await page.fill("#key","id");
      await page.press("#key","Enter");
      assert.equal(await page.inputValue("#result"),searchResult);
      assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      await page.fill("#key","");
      await page.click("#select");
      assert.deepEqual(JSON.parse(await page.inputValue("#result")),[{pointer:"/",value:"空"}]);
      await page.selectOption("#lookup","path");
      assert.equal(await page.inputValue("#pointer"),"/ID");
      await page.click("#select");
      assert.equal(await page.inputValue("#result"),"false");

      await page.click("#compare");
      for (const [before,after,want] of patches) {
        await page.fill("#source",before);
        await page.fill("#target",after);
        assert.ok(await page.isDisabled("#copy"));
        await page.press("#target","Control+Enter");
        assert.equal(await page.inputValue("#result"),want??"",after);
        assert.equal(await page.isDisabled("#copy"),!want);
        assert.equal(await page.locator("#status.invalid").count(),want?0:1);
      }
      assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      await page.fill("#target","{}");
      await page.click("#generate");
      assert.equal(await page.inputValue("#result"),'[{"op":"replace","path":"","value":{}}]');
      await page.click("#preview");
      assert.equal(await page.inputValue("#result"),"{}");
      assert.equal(await page.inputValue("#source"),"null");
      await page.selectOption("#direction","diff");
      assert.equal(await page.inputValue("#target"),"{}");
      await page.selectOption("#direction","apply");
      for (const [text,patch,want] of applications) {
        await page.fill("#source",text);
        await page.fill("#target",patch);
        await page.press("#target","Control+Enter");
        assert.equal(await page.inputValue("#result"),want??"",patch);
        assert.equal(await page.isDisabled("#copy"),!want);
        assert.equal(await page.inputValue("#source"),text);
        assert.equal(await page.locator("#status.invalid").count(),want?0:1);
      }
      assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      const applyDraft=await page.inputValue("#target");
      await page.selectOption("#direction","merge");
      assert.equal(await page.inputValue("#target"),"");
      for (const [text,patch,want] of merges) {
        await page.fill("#source",text);
        await page.fill("#target",patch);
        assert.equal(await page.inputValue("#result"),"");
        await page.press("#target","Control+Enter");
        assert.equal(await page.inputValue("#result"),want??"",patch);
        assert.equal(await page.isDisabled("#copy"),!want);
        assert.ok(await page.isHidden("#preview"));
        assert.equal(await page.inputValue("#source"),text);
      }
      assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      await page.selectOption("#direction","apply");
      assert.equal(await page.inputValue("#target"),applyDraft);
      await page.selectOption("#direction","merge");
      assert.equal(await page.inputValue("#target"),merges.at(-1)[1]);
      await page.selectOption("#direction","diff");
      assert.equal(await page.inputValue("#target"),"{}");
      await page.click("#compare");
      assert.equal(await page.inputValue("#result"),"");
      await page.click("#jsonl");
      for(const [mode,want] of logReports) {
        await page.fill("#source",logInput);
        await page.click("#"+mode);
        assert.equal(await page.inputValue("#result"),want);
        assert.match(await page.textContent("#status"),/✓ · 3 /);
        await page.fill("#source","\n \t\n");
        await page.click("#"+mode);
        assert.equal(await page.inputValue("#result"),"[]");
      }
      await page.fill("#source",'\n{"💡":1,"💡":2}\n{"💡":3}');
      await page.click("#duplicates-jsonl");
      assert.deepEqual(JSON.parse(await page.inputValue("#result")),[{pointer:"/💡",first_line:2,first_column:2,line:2,column:8}]);
      await page.fill("#source",logInput);
      await page.click("#summary-jsonl");
      assert.equal(await page.inputValue("#result"),logSummary);
      assert.match(await page.textContent("#status"),/✓ · 3 /);
      await page.fill("#source"," \n\t");
      await page.click("#summary-jsonl");
      assert.equal(JSON.parse(await page.inputValue("#result")).records,0);
      await page.fill("#source","\n"+lines+"\n");
      await page.press("#source","Control+Enter");
      assert.match(await page.textContent("#status"),/✓ · 6 /);
      assert.ok(await page.isDisabled("#copy"));
      await page.click("#from-jsonl");
      assert.equal(await page.inputValue("#result"),array);
      await page.fill("#source",array);
      await page.click("#to-jsonl");
      assert.equal(await page.inputValue("#result"),lines);
      await page.fill("#source","true\n\n{}\n[1,]");
      for (const id of ["from-jsonl","validate-jsonl","summary-jsonl","duplicates-jsonl","flatten-jsonl"]) {
        await page.click("#"+id);
        assert.match(await page.textContent("#status.invalid"),/JSONL 4 /);
        assert.equal(await page.inputValue("#result"),"");
        assert.ok(await page.isDisabled("#copy"));
      }
      assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth>innerWidth),false);
      await page.click("#jsonl");
      await page.fill("#source",raw);
      await page.click("#validate");
      assert.equal(await page.isDisabled("#copy"),true);
      await page.press("#source","Control+Enter");
      assert.equal(await page.inputValue("#result"),pretty);
      assert.equal(await page.inputValue("#source"),raw);
      await page.fill("#source",pretty);
      await page.click("#compact");
      assert.equal(await page.inputValue("#result"),raw);
      assert.equal(await page.isDisabled("#copy"),false);
      await page.click("#copy");
      await page.fill("#source",flattenSource);
      await page.click("#summary");
      assert.equal(await page.inputValue("#result"),summary);
      assert.equal(await page.inputValue("#source"),flattenSource);
      for(const [input,output] of [[flattenSource,paths],["-0.00",'[\n{"pointer":"","value":-0.00}\n]'],["{ }",'[\n{"pointer":"","value":{}}\n]']]){
        await page.fill("#source",input);
        await page.click("#flatten");
        assert.equal(await page.inputValue("#result"),output);
        assert.equal(await page.inputValue("#source"),input);
      }
      await page.fill("#source",JSON.stringify({["遠".repeat(1500)]:Array(1001).fill(0)}));
      await page.click("#flatten");
      assert.equal(await page.inputValue("#result"),"");
      assert.ok(await page.isDisabled("#copy"));
      await page.fill("#source",repeated);
      await page.click("#duplicates");
      assert.equal(await page.inputValue("#result"),duplicateOutput);
      assert.equal(await page.inputValue("#source"),repeated);
      await page.fill("#source",'[{"a":1},{"a":2}]');
      await page.click("#duplicates");
      assert.equal(await page.inputValue("#result"),"[]");
      await page.fill("#source",unsorted);
      await page.click("#sort");
      assert.equal(await page.inputValue("#result"),sorted);
      assert.equal(await page.inputValue("#source"),unsorted);
      await page.fill("#source",doc);
      for (const [pointer,want] of keyCases) {
        await page.fill("#pointer",pointer);
        await page.click("#keys");
        assert.equal(await page.inputValue("#result"),want??"",pointer);
        assert.equal(await page.isDisabled("#copy"),want===undefined);
        assert.equal(await page.inputValue("#source"),doc);
      }
      for (const [pointer,want] of selections) {
        await page.fill("#pointer",pointer);
        assert.equal(await page.inputValue("#result"),"");
        await page.press("#pointer","Enter");
        assert.equal(await page.inputValue("#result"),want??"",pointer);
        assert.equal(await page.isDisabled("#copy"),want===undefined);
        assert.equal(await page.locator("#status.invalid").count(),Number(want===undefined));
      }
      await page.fill("#pointer","/");
      await page.click("#select");
      assert.equal(await page.inputValue("#result"),"true");
      await page.click("#compact");
      assert.equal(await page.inputValue("#result"),doc.replace(": 1e",":1e"));
      for (const invalid of ["[1,]", "[".repeat(129)+"]".repeat(129)]) {
        await page.fill("#source",invalid);
        assert.equal(await page.inputValue("#result"),"");
        await page.click("#pretty");
        assert.equal(await page.isDisabled("#copy"),true);
        assert.equal(await page.locator("#status.invalid").count(),1);
      }
      assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth>innerWidth),false);
      await page.click("#batch");
      assert.ok(await page.isHidden("#extract"));
      const field = index => page.locator("#fields input").nth(index);
      await field(0).fill('序"號');
      await field(1).fill("/a~1b/~0/0");
      await page.click("#add");
      await field(2).fill("內容");
      await field(3).fill("/data");
      const rows = ['{"a/b":{"~":[9007199254740993]},"data":[true, "a\\u002fb"]}',
                    '{"a/b":{"~":[1.230e+21]},"data":null}'];
      const expected='[{"序\\"號":9007199254740993,"內容":[true, "a\\u002fb"]},{"序\\"號":1.230e+21,"內容":null}]';
      for (const [format,input] of [["array","["+rows.join(",")+"]"],["jsonl",rows.join("\n\n")]]) {
        await page.selectOption("#format",format);
        await page.fill("#source",input);
        await page.press("#source","Control+Enter");
        assert.equal(await page.inputValue("#result"),expected);
        assert.equal(await page.getAttribute("#result","wrap"),"soft");
        await page.click("#steps");
        const steps=await page.inputValue("#result");
        assert.deepEqual(JSON.parse(steps),[{op:"project",from:format,fields:[
          {name:'序"號',pointer:"/a~1b/~0/0"},{name:"內容",pointer:"/data"}]}]);
        if (binary) {
          const run=spawnSync(binary,["--transform",steps],{input,encoding:"utf8"});
          assert.equal(run.status,0,run.stderr);
          assert.equal(run.stdout,expected);
        }
      }
      const nested=rows.map(row=>'{"a/b":[{"~":['+row+']}]}');
      const rowPath="/a~1b/0/~0";
      await page.fill("#rows-pointer",rowPath);
      assert.ok(await page.isDisabled("#copy"));
      for (const [format,input] of [
        ["array",'{"a/b":[{"~":['+rows.join(",")+']}]}'],
        ["jsonl",nested.join('\n\n{"a/b":[{"~":[]}]}\n')]
      ]) {
        await page.selectOption("#format",format);
        await page.fill("#source",input);
        await page.click("#project");
        assert.equal(await page.inputValue("#result"),expected);
        await page.click("#steps");
        const steps=await page.inputValue("#result");
        assert.equal(JSON.parse(steps)[0].rows_pointer,rowPath);
        if (binary) {
          const run=spawnSync(binary,["--transform",steps],{input,encoding:"utf8"});
          assert.equal(run.status,0,run.stderr);
          assert.equal(run.stdout,expected);
        }
      }
      for (const line of ['{}','{"a/b":[{"~":"[]"}]}','{"a/b":[{"~":[],"\\u007e":[]}]}']) {
        await page.fill("#source",nested[0]+"\n\n"+line);
        await page.click("#project");
        assert.match(await page.textContent("#status.invalid"),/JSONL 3/);
        assert.equal(await page.inputValue("#result"),"");
        assert.ok(await page.isDisabled("#copy"));
      }
      await page.fill("#rows-pointer","/~2");
      await page.click("#steps");
      assert.ok(await page.isDisabled("#copy"));
      await page.fill("#rows-pointer","");
      await field(2).fill('序"號');
      assert.ok(await page.isDisabled("#copy"));
      await page.click("#project");
      assert.equal(await page.locator("#status.invalid").count(),1);
      await field(2).fill("內容");
      await page.fill("#source",rows[0]+'\n\n{"a/b":{"~":[1]},"data":1,"\\u0064ata":2}');
      await page.click("#project");
      assert.match(await page.textContent("#status.invalid"),/3.*2/);
      assert.equal(await page.inputValue("#result"),"");
      await page.locator(".field button").last().click();
      await page.click("#project");
      assert.equal(await page.inputValue("#result"),'[{"序\\"號":9007199254740993},{"序\\"號":1}]');
      assert.ok(await page.locator(".field button").first().isDisabled());
      await page.evaluate(()=>{for(let n=0;n<17;n++)document.getElementById("add").click();});
      assert.equal(await page.locator(".field").count(),16);
      assert.ok(await page.isDisabled("#add"));
      assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      await page.click("#batch");
      assert.equal(await page.inputValue("#result"),"");
      assert.equal(await page.inputValue("#pointer"),"/");
      assert.deepEqual(errors,[]);
      await page.close();
    }
    console.log(engine.name(),"四語介面、JSON Patch 產生與套用、合併設定、寬窄視窗、驗證、縮排、壓縮、鍵名排序、JSONL 驗證與互轉、鍵名與索引、指標取值、批次取欄與步驟、失效結果清除通過");
  } finally { await browser.close(); }
}
(async()=>{await check(chromium);await check(webkit);})().catch(e=>{console.error(e);process.exitCode=1;});
