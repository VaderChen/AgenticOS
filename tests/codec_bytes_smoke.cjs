"use strict";
// 僅驗證新增的位元組表示法，使用 Node 自行產生預期資料。
const assert=require("node:assert/strict");
const {spawnSync}=require("node:child_process");
const binary=process.argv[2]||"target/debug/agenticos";
function run(args,input="",bad=false){
  const r=spawnSync(binary,args,{input,maxBuffer:16*1024*1024});
  if(bad){
    assert.notEqual(r.status,0);
    assert.equal(r.stdout.length,0);
  }else assert.equal(r.status,0,r.stderr.toString());
  return r.stdout;
}
const values=Array.from({length:256},(_,i)=>i);
const bytes=Buffer.from(values);
const hex=values.map(n=>n.toString(16).padStart(2,"0").toUpperCase());
const formats={
  binary:values.map(v=>v.toString(2).padStart(8,"0")).join(" "),
  octal:values.map(v=>v.toString(8).padStart(3,"0")).join(" "),
  "json-bytes":JSON.stringify(values),
  "hex-array":"{0x"+hex.join(", 0x")+"}",
  "hex-escape":"\\x"+hex.join("\\x")
};
const invalid={
  binary:["1","0000 1111","00000002","+0000000"],
  octal:["400","008","00","+11"],
  "json-bytes":["[256]","[00]","[1,]","[-1]","[2.0]","[1e1]","[true]","[1,,2]"],
  "hex-array":["{0x1}","{,}","{0x01,,}","{0x100}","{0xGG}"],
  "hex-escape":["\\x1","\\xZZ","\\x01 \\x02","\\x001"]
};
const entries=Object.entries(formats);
for(const [format,encoded] of entries){
  assert.equal(run(["--codec","raw",format],bytes).toString(),encoded);
  assert.deepEqual(run(["--codec",format,"raw"],encoded),bytes);
  for(const bad of invalid[format])run(["--codec",format,"raw"],bad,true);
}
assert.equal(run(["--codec","hex-array","json-bytes"]," { 0Xff,\n 0x00, } ").toString(),"[255,0]");
const steps=entries.slice(1).map(([to],i)=>({op:"codec",from:entries[i][0],to}));
assert.equal(run(["--transform",JSON.stringify(steps)],formats.binary).toString(),formats["hex-escape"]);
for(const term of ["JSON 位元組陣列","hex array","十六進位跳脫"]){
  const t=JSON.parse(run(["--find-tools",term,"--limit","1","--json"])).matches[0].tool;
  assert.equal(t.name,"data_codec",term);
  for(const field of ["from","to"])for(const [key] of entries)
    assert.ok(t.parameters.properties[field].enum.includes(key));
}
for(const deferred of [false,true]){
  const args=["--mcp","--allow","data_codec"];
  if(deferred)args.push("--defer-tools");
  const requests=[{id:1,method:"initialize",params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"}];
  const expected=new Map();
  for(const [from,text] of entries)for(const [to,output] of entries){
    const target={name:"data_codec",arguments:{from,to,text}};
    const id=requests.length;
    requests.push({id,method:"tools/call",params:deferred?{name:"agenticos.call",arguments:target}:target});
    expected.set(id,output);
  }
  const input=requests.map(r=>JSON.stringify({jsonrpc:"2.0",...r})+"\n").join("");
  for(const line of run(args,input).toString().trim().split("\n")){
    const {id,result}=JSON.parse(line);
    if(id===1)continue;
    assert.equal(result.structuredContent.text,expected.get(id));
    expected.delete(id);
  }
  assert.equal(expected.size,0);
}
console.log("五種位元組格式的完整位元組範圍、無效輸入、Agent 管線、工具探索和兩種 MCP 模式通過");
async function gui(){
  const {webkit}=require("playwright");
  const pkg=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="development.codec").package);
  const browser=await webkit.launch();
  try{
    const page=await browser.newPage({locale:"zh-TW",viewport:{width:360,height:640}});
    await page.setContent(pkg.view.html.replace('<script defer src="/app.js"></script>',""));
    await page.addScriptTag({content:pkg.view.script});
    for(const [key,encoded] of entries){
      await page.selectOption("#from","hex");
      await page.selectOption("#to",key);
      await page.fill("#source",hex.join(""));
      await page.click("#convert");
      assert.equal(await page.inputValue("#result"),encoded);
      assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      await page.click("#swap");
      assert.equal(await page.inputValue("#result"),hex.join(""));
      for(const bad of invalid[key]){
        await page.fill("#source",bad);
        await page.click("#convert");
        assert.ok(await page.isDisabled("#copy"));
        assert.ok(await page.locator("#status.invalid").count());
      }
    }
    console.log("WebKit 窄視窗五種格式、反向交換與錯誤提示通過");
  }finally{await browser.close();}
}
gui().catch(e=>{console.error(e);process.exitCode=1;});
