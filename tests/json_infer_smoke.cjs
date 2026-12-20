"use strict";
// 比對原始數值、可選欄位、無效輸入與各入口共用的規格。
const assert=require("node:assert/strict");
const {execFileSync,spawnSync}=require("node:child_process");
const fs=require("node:fs");
const bin=process.argv[2]||"target/debug/agenticos";
function run(args,input=""){
  return execFileSync(bin,args,{input,encoding:"utf8",maxBuffer:8*1024*1024}).trimEnd();
}
const mode="infer-schema",lines=mode+"-jsonl";
const samples=['{"id":1,"name":"private-sample","tags":[]}',
  '{"id":2,"name":null,"tags":["user",1],"extra":false}', '{"id":3,"name":"ok","tags":[true]}'];
const expected={type:"object",required:["id","name","tags"],properties:{
  id:{type:"integer"},name:{type:["null","string"]},tags:{type:"array",items:{type:["boolean","integer","string"]}},
  extra:{type:"boolean"}
}};
const cases=[
  [mode,"["+samples.join(",")+"]",{type:"array",items:expected}],
  [lines,samples.join("\r\n \t\r\n"),expected],
  [mode,'[1e9999,null,9007199254740993,false,[],{},{"x":0}]',
    {type:"array",items:{type:["null","boolean","number","array","object"],properties:{x:{type:"integer"}}}}],
  [mode,'{"2":null,"10":true,"__proto__":{},"😀":[],"\uE000":0,"a/b~":1.00}'],
  [mode,'{"a":[[{"id":0}],[],[{"id":3,"z":2}]]}'],
  [lines,'null\n{}\n{"id":1}\n'],
  [mode,"[]",{type:"array"}],
  [mode,"[".repeat(20)+"0"+"]".repeat(20)]
];
const bad=[[mode,'[{"a":1,"\\u0061":2}]'],[mode,"[".repeat(21)+"0"+"]".repeat(21)],
  [mode,'{"s":"\\ud800"}'], [lines,'{}\n\n{"x":1,"x":2}'], [lines,"  \n\t"]];
const view=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="development.json").package).view;
const digest=require("node:crypto").createHash("sha256").update(JSON.stringify(view)).digest("hex");
const updates=fs.readFileSync("apps/bundled-view-updates.tsv","utf8").split("\n").filter(r=>r.startsWith("development.json\t"));
assert(updates.length&&updates.every(r=>r.split("\t")[2]===digest));
for(const entry of cases){
  const [op,text,want]=entry;
  const result=run(["--json-tools",op],text);
  entry[3]=result;
  if(want)assert.deepEqual(JSON.parse(result),want);
  assert(!result.includes("private-sample"));
  assert.equal(run(["--transform",JSON.stringify([{op:"json",mode:op}])],text),result);
}
for(const query of ["推導 JSON Schema","infer JSON schema","JSON Schema を推論","JSON 스키마 추론"]){
  const found=JSON.parse(run(["--find-tools",query,"--limit","1","--json"])).matches[0].tool;
  assert.equal(found.name,"json_tools");
  for(const op of [mode,lines])assert(found.parameters.properties.mode.enum.includes(op));
}
for(const n of [4096,4097]){
  const text=JSON.stringify(Object.fromEntries(Array.from({length:n},(_,i)=>[i,null])));
  const p=spawnSync(bin,["--json-tools",mode],{input:text,encoding:"utf8"});
  assert.equal(p.status===0,n===4096);
}
for(const [op,text] of bad){
  const p=spawnSync(bin,["--json-tools",op],{input:text,encoding:"utf8"});
  assert(p.status!==0&&!p.stdout);
  if(text.startsWith("{}"))assert.match(p.stderr,/第 3 行/);
}
for(const [op,text,,output] of cases.slice(0,2)){
  const job={name:"json_tools",arguments:{mode:op,text}};
  const want={valid:true,text:output};
  assert.deepEqual(JSON.parse(run(["--local-tool",job.name],JSON.stringify(job.arguments))),want);
  for(const deferred of [false,true]){
    const msgs=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},
      {method:"notifications/initialized"},{id:2,method:"tools/call",params:deferred?{name:"agenticos.call",arguments:job}:job}];
    const reply=run(["--mcp","--allow",job.name,...(deferred?["--defer-tools"]:[])],
      msgs.map(m=>JSON.stringify({jsonrpc:"2.0",...m})+"\n").join(""));
    assert.deepEqual(JSON.parse(reply.split("\n").at(-1)).result.structuredContent,want);
  }
}
for(const [value,valid] of [[JSON.parse(samples[0]),true],[{name:null,tags:[]},false],[{id:1,name:1,tags:[]},false]]){
  const request=JSON.stringify({schema:JSON.parse(cases[1][3]),value});
  assert.equal(JSON.parse(run(["--local-tool","output_check"],JSON.stringify({request}))).valid,valid);
}
console.log("CLI、轉換流程、直接與按需 MCP、輸出規格驗證通過");
async function gui(){
  const {chromium,webkit}=require("playwright");
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch(engine===webkit&&process.env.WEBKIT_BIN?{executablePath:process.env.WEBKIT_BIN}:{});
    try{
      for(const locale of ["zh-TW","en","ja","ko"]){
        const page=await browser.newPage({locale,viewport:{width:360,height:740}});
        const errors=[];
        page.on("pageerror",e=>errors.push(e.message));
        await page.setContent(view.html.replace('<script defer src="/app.js"></script>',""));
        await page.addScriptTag({content:view.script});
        for(const [op,text,,output] of [...cases,...bad]){
          if(op===lines&&!await page.isVisible("#lines"))await page.click("#jsonl");
          await page.fill("#source",text);
          await page.click("#"+op);
          assert.equal(await page.inputValue("#result"),output||"",await page.innerText("#status"));
          assert.equal(await page.isDisabled("#copy"),!output);
          if(output&&locale==="zh-TW")assert.match(await page.innerText("#status"),/規格草稿/);
          assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        }
        if(process.argv[3]&&locale==="zh-TW"){
          await page.setViewportSize({width:1280,height:900});
          await page.click("#jsonl");
          await page.fill("#source",JSON.stringify([{id:1,active:true},{id:2,active:null,tag:"draft"}],null,2));
          await page.click("#"+mode);
          await page.screenshot({path:process.argv[3]+"/"+engine.name()+"-schema.png"});
        }
        assert.deepEqual(errors,[]);
        await page.close();
      }
      console.log(engine.name(),"四語介面與 CLI 逐字一致");
    }finally{await browser.close();}
  }
}
if(!process.argv.includes("--cli"))gui().catch(e=>{console.error(e);process.exitCode=1;});
