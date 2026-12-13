"use strict";
const assert = require("node:assert/strict");
const {spawnSync} = require("node:child_process");
const {chromium,webkit} = require("playwright");
const binary = process.argv[2] || "target/debug/agenticos";
function run(args,input=""){
  const r=spawnSync(binary,args,{input,encoding:"utf8",maxBuffer:16*1024*1024});
  assert.equal(r.status,0,r.stderr);
  return r.stdout.trim();
}
const invoke=(name,args)=>JSON.parse(run(["--local-tool",name],JSON.stringify(args)));
const apps=JSON.parse(run(["--bundled-apps-json"]));
const catalog=JSON.parse(run(["--local-tool","--list"]));
const names=catalog.tools.map(t=>t.name);
assert.equal(new Set(names).size,names.length);
for(const key of ["desktop.local_time","text_stats","timestamp_convert","calculate","json_tools","table_query","current_identity"])assert.ok(names.includes(key),key);
for(const [q,n] of [["時間戳轉換","timestamp_convert"],["字數統計","text_stats"]])
  assert.equal(JSON.parse(run(["--find-tools",q,"--limit","1","--json"])).matches[0].tool.name,n);
const text="中文 a 🎵\n第二行\n \nend\n";
const stats=invoke("text_stats",{text});
assert.deepEqual(stats,{words:5,characters:[...text].length,non_space:10,paragraphs:2,lines:4,bytes:Buffer.byteLength(text)});
const rpc=(id,method,params={})=>JSON.stringify({jsonrpc:"2.0",id,method,params});
const call=(id,name,args)=>rpc(id,"tools/call",{name,arguments:args});
const replies=run(["--mcp"],[
  rpc(0,"tools/list"),rpc(1,"initialize",{protocolVersion:"2025-11-25",capabilities:{},clientInfo:{name:"smoke",version:"1"}}),
  rpc(undefined,"notifications/initialized"),rpc(2,"tools/list"),call(3,"text_stats",{text}),
  call(4,"timestamp_convert",{text:"-1",from:"ms"}),call(5,"text_stats",{extra:"x"}),
  call(6,"unknown",{}),"{","a".repeat(262146),rpc("ok","ping"),call(7,"calculate",{expression:"convert(1,GiB,MiB)"})
].join("\n")+"\n").split("\n").map(line=>JSON.parse(line));
assert.equal(replies.length,11);
assert.equal(replies[0].error.code,-32002);
assert.equal(replies[1].result.protocolVersion,"2025-11-25");
assert.deepEqual(replies[2].result,catalog);
assert.deepEqual(replies[3].result.structuredContent,stats);
assert.equal(replies[4].result.structuredContent.utc,"1969-12-31T23:59:59.999Z");
assert.equal(replies[5].result.isError,true);
assert.ok(replies[6].error||replies[6].result.isError);
assert.equal(replies[7].error.code,-32700);
assert.equal(replies[8].error.code,-32600);
assert.equal(replies[9].id,"ok");
assert.equal(replies[10].result.structuredContent.value,1024);
console.log("本機 CLI、MCP 與工具探索通過",names.length);
(async()=>{
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch();
    try{
      const page=await browser.newPage({locale:"zh-TW",viewport:{width:344,height:480}});
      const errors=[];
      page.on("pageerror",e=>errors.push(e.message));
      async function open(id){
        const {view}=JSON.parse(apps.find(a=>a.id===id).package);
        await page.setContent(view.html.replace('<script defer src="/app.js"></script>',""));
        await page.addScriptTag({content:view.script});
        assert.deepEqual(errors,[]);
        assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),true);
      }
      const values=()=>page.locator("dd").allTextContents();
      await open("office.text-stats");
      await page.fill("#input",text);
      assert.deepEqual((await values()).map(Number),[stats.characters,stats.non_space,stats.words,4,2,stats.bytes]);
      await page.click("#reset");
      assert.deepEqual((await values()).map(Number),Array(6).fill(0));
      await open("development.timestamp");
      await page.selectOption("select",{index:2});
      for(const text of ["2024-02-29T08:00:00.123+08:00","1969-12-31T23:59:59.999Z"]){
        await page.fill("#input",text);
        const v=invoke("timestamp_convert",{text,from:"rfc3339"});
        assert.deepEqual(await values(),[v.utc,String(v.seconds),String(v.milliseconds)]);
      }
      await page.fill("#input","2025-02-29T00:00:00Z");
      assert.deepEqual(await values(),[]);
      await open("utilities.units");
      const selectors=page.locator("select");
      for(const [i,from,to,n] of [[0,"km","m",3],[4,"GiB","MiB",1],[7,"F","C",68]]){
        await selectors.nth(0).selectOption({index:i});
        await selectors.nth(1).selectOption(from);
        await selectors.nth(2).selectOption(to);
        await page.fill("#input",String(n));
        assert.deepEqual(await values(),[String(invoke("calculate",{expression:`convert(${n},${from},${to})`}).value)]);
      }
      await page.click('button[title="對調"]');
      await page.fill("#input","0");
      assert.deepEqual(await values(),["32"]);
      assert.deepEqual(errors,[]);
      console.log(engine.name(),"三個應用程式通過");
    }finally{await browser.close();}
  }
})().catch(e=>{console.error(e);process.exitCode=1});
