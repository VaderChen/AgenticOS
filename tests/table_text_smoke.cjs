"use strict";
// 使用桌面實際封裝，比對四語系、CLI、Agent 轉換管線與本機 MCP。
const assert=require("node:assert/strict");
const {spawnSync}=require("node:child_process");
const {chromium,webkit}=require("playwright");
const binary=process.argv[2]||"target/debug/agenticos";
function run(args,input){
  const r=spawnSync(binary,args,{input,encoding:"utf8",maxBuffer:16*1024*1024});
  assert.equal(r.status,0,r.stderr);
  return r.stdout;
}
const cases=[
  ["uppercase","id,城市\n001,Straße\n002,άλφα","ID,城市\n001,STRASSE\n002,ΆΛΦΑ"],
  ["lowercase","ID,城市\n001,ΑΘΗΝΟΣ\n002,ÉCOLE","id,城市\n001,αθηνος\n002,école"],
  ["compact",' ID　,姓名\n001,"  王　 小\t明\n先生 "\n002,　\n003,A\u00a0 B','ID,姓名\n001,王 小 明 先生\n002,\n003,A B'],
  ["trim","  ID ,姓名\n 001, A   B  ","ID,姓名\n001,A   B"],
  ["halfwidth","ＩＤ,名稱\n００１,Ａ","ID,名稱\n001,A"]
];
const app=JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="development.table");
const {view}=JSON.parse(app.package);
const requests=[
  {id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},
  {method:"notifications/initialized",params:{}}
];
for(const [action,text,want] of cases){
  const spec={from:"csv",to:"csv",action};
  assert.equal(run(["--table","csv","csv","--action",action],text),want);
  assert.equal(run(["--transform",JSON.stringify([{op:"table",...spec}])],text),want);
  requests.push({id:requests.length,method:"tools/call",params:{name:"table_tools",arguments:{...spec,text}}});
}
const response=run(["--mcp","--allow","table_tools"],requests.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n");
const replies=response.trim().split("\n").map(line=>JSON.parse(line));
cases.forEach(([, ,want],i)=>assert.equal(replies.find(r=>r.id===i+2).result.structuredContent.text,want));
const steps=["compact","uppercase"].map(action=>({op:"table",action,from:"csv",to:"csv"}));
assert.equal(run(["--transform",JSON.stringify(steps)]," code , name \n 001, li  ming "),"CODE,NAME\n001,LI MING");
(async()=>{
  for(const engine of [webkit,chromium]){
    const browser=await engine.launch();
    try{
      for(const [locale,width] of [["zh-TW",820],["en",360],["ja",360],["ko",620]]){
        const p=await browser.newPage({locale,viewport:{width,height:580}});
        p.setDefaultTimeout(4000);
        await p.route("**/*",r=>r.fulfill(r.request().url().endsWith(".js")?
          {body:view.script,contentType:"text/javascript; charset=utf-8"}:
          {body:view.html,contentType:"text/html; charset=utf-8"}));
        await p.goto("https://table.test/");
        await p.selectOption("#from","csv");
        await p.selectOption("#to","csv");
        for(const [op,text,want] of cases){
          await p.fill("#source",text);
          await p.selectOption("#action",op);
          await p.click("#convert");
          assert.equal(await p.inputValue("#result"),want);
          assert.equal(await p.inputValue("#source"),text);
        }
        await p.selectOption("#to","records");
        await p.selectOption("#action","uppercase");
        await p.fill("#source","id,ID\n1,2");
        await p.click("#convert");
        assert.equal(await p.inputValue("#result"),"");
        await p.close();
      }
      console.log(engine.name(),"四語系表格文字整理通過");
    }finally{await browser.close()}
  }
})().catch(e=>{console.error(e);process.exitCode=1});
