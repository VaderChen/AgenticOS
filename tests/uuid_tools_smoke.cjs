"use strict";
const assert=require("node:assert/strict");
const {spawnSync}=require("node:child_process");
const {webkit,chromium}=require("playwright");
const binary=process.argv[2]||"target/debug/agenticos";
function run(args,input){
  const result=spawnSync(binary,args,{input,encoding:"utf8",maxBuffer:16*1024*1024});
  assert.equal(result.status,0,result.stderr);
  return JSON.parse(result.stdout);
}
function mcp(name,args,deferred=false){
  const messages=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},
    {method:"notifications/initialized"},{method:"tools/call",id:2,params:deferred?{name:"agenticos.call",arguments:{name,arguments:args}}:{name,arguments:args}}];
  const input=messages.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n";
  const r=spawnSync(binary,["--mcp","--allow","uuid_generate,uuid_inspect,uuid_convert,uuid_filter",...(deferred?["--defer-tools"]:[])],{input,encoding:"utf8"});
  assert.equal(r.status,0,r.stderr);
  return JSON.parse(r.stdout.trim().split("\n").at(-1)).result;
}
const app=JSON.parse(run(["--bundled-apps-json"]).find(a=>a.id==="development.uuid").package);
assert.equal(app.category,"development");
for(const [q,name] of [["產生 UUID","uuid_generate"],["檢查 UUID","uuid_inspect"],["UUID v1 轉 v6","uuid_inspect"],["convert UUID v6 to v1","uuid_inspect"],["generate UUID","uuid_generate"],["UUID を解析","uuid_inspect"],["UUID 생성","uuid_generate"]]){
  const tool=run(["--find-tools",q,"--limit","1","--json"]).matches[0].tool;
  assert.equal(tool.name,name);
  if(name==="uuid_generate")assert.deepEqual(tool.parameters.properties.version.enum,["v4","v7"]);
}
const vector="017F22E2-79B0-7CC3-98C4-DC0C0C07398F";
const inspect=text=>run(["--uuid","inspect",text,"--json"]);
const reference=inspect(vector);
assert.equal(reference.guid_le,"guid-le:e2227f01b079c37c98c4dc0c0c07398f");
assert.equal(reference.base64url,Buffer.from(reference.compact,"hex").toString("base64url"));
assert.equal(reference.braced,"{"+vector+"}");
assert.equal(reference.decimal,"dec:"+BigInt("0x"+reference.compact));
const badDecimal=["dec:","dec:-1","dec:+1","dec:1.2","dec:1e2","dec:"+(1n<<128n),"dec:"+"0".repeat(40),"dec:1"];
for(const text of badDecimal)assert(mcp("uuid_inspect",{text}).isError);
assert.equal(inspect("DEC:000").version,"nil");
for(const text of [reference.guid_le,reference.base64url,reference.braced,reference.decimal]){
  assert.deepEqual(inspect(text),reference);
  assert.deepEqual(mcp("uuid_inspect",{text}).structuredContent,reference);
}
for(const text of [reference.guid_le.slice(1),reference.base64url+"==",reference.base64url.slice(0,-1)+"x"])
  assert(mcp("uuid_inspect",{text}).isError);
const v1="c232ab00-9414-11ec-b3c8-9f6bdeced846",v6="1ec9414c-232a-6b00-b3c8-9f6bdeced846";
assert.equal(inspect(v1).converted_v6,v6);
assert.equal(inspect(v6).converted_v1,v1);
const timed=[v1,v6,"13813fff-1dd2-11b2-8000-000000000000","00000000-0000-6000-8000-000000000000","ffffffff-ffff-1fff-bfff-ffffffffffff"].map(text=>{
  const data=inspect(text);
  assert.deepEqual(mcp("uuid_inspect",{text}).structuredContent,data);
  assert.equal(inspect(data.converted_v1||data.converted_v6)["converted_"+data.version],text);
  return data;
});
assert.equal(timed[2].utc,"1969-12-31T23:59:59.9999999Z");
assert.equal(timed[3].utc,"1582-10-15T00:00:00.0000000Z");
assert.equal(timed[4].gregorian_100ns,"1152921504606846975");
assert.equal(reference.milliseconds,1645557742000);
assert.equal(reference.utc,"2022-02-22T19:22:22.000Z");
assert.deepEqual(mcp("uuid_inspect",{text:vector}).structuredContent,reference);
for(const version of ["v4","v7"]){
  const result=mcp("uuid_generate",{version,count:"100",format:"standard"}).structuredContent;
  assert.equal(new Set(result.values).size,100);
  for(const id of result.values){
    assert.match(id,/^[0-9a-f]{8}-[0-9a-f]{4}-[47][0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/);
    assert.equal("v"+id[14],version);
  }
  if(version==="v7")assert.deepEqual(result.values,result.values.slice().sort());
}
for(const count of ["0","101","1.5"])assert.ok(mcp("uuid_generate",{version:"v4",count,format:"standard"}).isError);
assert.ok(mcp("uuid_inspect",{text:"not-an-id"}).isError);
const samples=[reference.guid_le,v1,reference.decimal,reference.braced,timed[2].compact];
const source=samples.join("\r\n")+"\r\n";
const formats=["standard","upper","compact","urn","guid_le","braced","decimal","base64url"];
const groups={unique:[[1,3,4],[2],[5]],duplicates:[[1,3,4]],singletons:[[2],[5]]};
for(const query of ["UUID 去重","find duplicate UUIDs","重複 UUID を検索","중복 UUID 찾기"])
  assert.equal(run(["--find-tools",query,"--limit","1","--json"]).matches[0].tool.name,"uuid_filter");
const expected={};
for(const format of formats){
  const values=[reference,timed[0],reference,reference,timed[2]].map(id=>id[format]);
  expected[format]=values;
  for(const [mode,lines] of Object.entries(groups)){
    const selected=lines.map(group=>values[group[0]-1]);
    const result={mode,format,input_count:5,count:lines.length,values:selected,lines};
    assert.deepEqual(run(["--uuid","filter",mode,format,"-","--json"],source),result);
    for(const deferred of [false,true])
      assert.deepEqual(mcp("uuid_filter",{text:source,format,mode},deferred).structuredContent,result);
  }
  const result={format,count:samples.length,values};
  assert.deepEqual(run(["--uuid","convert",format,"-","--json"],source),result);
  assert.deepEqual(run(["--local-tool","uuid_convert",JSON.stringify({format,text:source})]),result);
  for(const deferred of [false,true])
    assert.deepEqual(mcp("uuid_convert",{format,text:source},deferred).structuredContent,result);
}
assert.equal(run(["--uuid","convert","standard","--json"],(vector+"\n").repeat(100)).count,100);
for(const text of ["",(vector+"\n").repeat(101),vector+"\n\n"+v1,vector+"\ninvalid"," ".repeat(8192)+vector]){
  const bad=spawnSync(binary,["--uuid","convert","compact"],{input:text,encoding:"utf8"});
  assert.notEqual(bad.status,0);
  assert.equal(bad.stdout,"");
  if(text.startsWith(vector)&&text.length<200)assert.match(bad.stderr,/第 2 行/);
  assert(mcp("uuid_convert",{text,format:"compact"},true).isError);
  assert(mcp("uuid_filter",{text,format:"compact",mode:"unique"},true).isError);
}
assert.equal(run(["--find-tools","批次轉換 UUID","--json","--limit","1"]).matches[0].tool.name,"uuid_convert");
(async()=>{
  for(const engine of [webkit,chromium]){
    const browser=await engine.launch(engine===webkit?{executablePath:process.env.GAMES_WEBKIT_BIN}:{});
    try{
      for(const [locale,width] of [["zh-TW",720],["en",360],["ja",375],["ko",540]]){
        const page=await browser.newPage({locale,viewport:{width,height:540}});
        const errors=[];
        page.on("pageerror",e=>errors.push(e.message));
        await page.route("**/*",route=>{
          const script=route.request().url().endsWith("/app.js");
          return route.fulfill({body:script?app.view.script:app.view.html,contentType:script?"text/javascript; charset=utf-8":"text/html; charset=utf-8"});
        });
        await page.addInitScript(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{
          postMessage(s){window.copied=s;return "OK";}
        }}}}));
        await page.goto("https://uuid.test/");
        assert.equal(await page.title(),app.name[locale]);
        const ids=page.locator("#rows .value");
        assert.equal(inspect(await ids.first().textContent()).version,"v4");
        await page.selectOption("#version","v7");
        await page.fill("#count","100");
        await page.click("#run");
        const values=await ids.allTextContents();
        assert.equal(new Set(values).size,100);
        assert.deepEqual(values,values.slice().sort());
        const parsed=inspect(values[0]);
        assert.equal(parsed.version,"v7");
        assert.deepEqual(mcp("uuid_inspect",{text:values[0]}).structuredContent,parsed);
        await page.click("#copyAll");
        assert.equal(await page.evaluate(()=>window.copied),"clip\n"+values.join("\n"));
        for(const format of ["guid_le","base64url","decimal","braced","upper","compact","urn"]){
          await page.selectOption("#format",format);
          assert.equal(await ids.first().textContent(),parsed[format]);
        }
        await ids.first().click();
        assert.equal(await page.inputValue("#input"),parsed.urn);
        await page.fill("#input",vector);
        await page.press("#input","Enter");
        assert.deepEqual(await ids.allTextContents(),["v7",reference.utc,String(reference.milliseconds),reference.standard,reference.compact,vector,reference.urn,reference.guid_le,reference.base64url,reference.braced,reference.decimal]);
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth&&document.querySelector("#rows").scrollWidth<=document.querySelector("#rows").clientWidth+1));
        for(const text of [reference.base64url,reference.guid_le,reference.braced,reference.decimal]){
          await page.fill("#input",text);
          await page.press("#input","Enter");
          assert.equal(await ids.nth(3).textContent(),reference.standard);
        }
        for(const data of timed){
          const target=data.converted_v1||data.converted_v6;
          await page.fill("#input",data.urn);
          await page.press("#input","Enter");
          assert.deepEqual(await ids.allTextContents(),[data.version,data.utc,String(data.milliseconds),
            data.gregorian_100ns,target,data.standard,data.compact,data.upper,data.urn,data.guid_le,data.base64url,data.braced,data.decimal]);
          assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth&&document.querySelector("#rows").scrollWidth<=document.querySelector("#rows").clientWidth+1));
          await page.locator("#rows .row").nth(4).locator("button").last().click();
          assert.equal(await page.evaluate(()=>window.copied),"clip\n"+target);
          await ids.nth(4).click();
          assert.equal(await page.inputValue("#input"),target);
          assert.equal(await ids.nth(4).textContent(),data.standard);
          assert.equal(await ids.nth(1).textContent(),data.utc);
        }
        for(const text of badDecimal){
          await page.fill("#input",text);
          await page.press("#input","Enter");
          assert.equal(await ids.count(),0);
          assert.ok(await page.isVisible("#status.error"));
        }
        await page.fill("#input","<img src=x>");
        await page.click("#check");
        assert.equal(await ids.count(),0);
        assert.ok(await page.isVisible("#status.error"));
        await page.click("#generate");
        assert.equal(await ids.first().textContent(),parsed.urn);
        await page.click("#convert");
        await page.fill("#source",samples.join("\n")+"\n");
        await page.click("#apply");
        for(const format of formats){
          await page.selectOption("#target",format);
          assert.deepEqual(await ids.allTextContents(),expected[format]);
          await page.click("#copyAll");
          assert.equal(await page.evaluate(()=>window.copied),"clip\n"+expected[format].join("\n"));
          assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        }
        for(const [mode,groupsOfLines] of Object.entries(groups)){
          await page.selectOption("#filter",mode);
          const values=groupsOfLines.map(group=>expected.base64url[group[0]-1]);
          assert.deepEqual(await ids.allTextContents(),values);
          assert.deepEqual(await page.locator("#rows .key").allTextContents(),groupsOfLines.map(g=>g.join(", ")));
          await page.click("#copyAll");
          assert.equal(await page.evaluate(()=>window.copied),"clip\n"+values.join("\n"));
        }
        await page.fill("#source",(vector+"\n").repeat(100));
        await page.click("#apply");
        assert.equal(await ids.count(),0);
        assert.ok(await page.isDisabled("#copyAll"));
        await page.selectOption("#filter","duplicates");
        assert.equal(await ids.count(),1);
        assert.equal(await page.textContent("#rows .key"),Array.from({length:100},(_,i)=>i+1).join(", "));
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        await page.fill("#source",vector+"\ninvalid\n"+v1);
        await page.click("#apply");
        assert.equal(await ids.count(),0);
        assert.ok(await page.isDisabled("#copyAll"));
        assert.match(await page.textContent("#status.error"),/2/);
        assert.equal(await page.locator("#source").evaluate(el=>el.value.slice(el.selectionStart,el.selectionEnd)),"invalid");
        await page.click("#generate");
        assert.equal(await ids.first().textContent(),parsed.urn);
        await page.fill("#count","101");
        await page.click("#run");
        assert.equal(await ids.count(),0);
        assert.deepEqual(errors,[]);
        await page.close();
        console.log(engine.name(),locale,"通過");
      }
    }finally{await browser.close();}
  }
})().catch(e=>{console.error(e);process.exitCode=1;});
