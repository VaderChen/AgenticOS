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
function mcp(name,args){
  const messages=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},
    {method:"notifications/initialized"},{method:"tools/call",id:2,params:{name,arguments:args}}];
  const input=messages.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n";
  const r=spawnSync(binary,["--mcp","--allow","data_checksums"],{input,encoding:"utf8"});
  assert.equal(r.status,0,r.stderr);
  return JSON.parse(r.stdout.trim().split("\n").at(-1)).result;
}
const crypto=require("node:crypto");
const app=JSON.parse(run(["--bundled-apps-json"]).find(a=>a.id==="development.checksums").package);
assert.equal(app.revision,6);
const upgrades=require("node:fs").readFileSync("apps/bundled-view-updates.tsv","utf8").split("\n").filter(x=>x.startsWith(app.id+"\t"));
const digest=crypto.createHash("sha256").update(JSON.stringify(app.view)).digest("hex");
assert.ok(upgrades.length>=2 && upgrades.every(row=>row.split("\t")[2]===digest));
assert.equal(app.category,"development");
for(const q of ["比對校驗碼","verify checksum","チェックサム","체크섬"]){
  const tool=run(["--find-tools",q,"--limit","1","--json"]).matches[0].tool;
  assert.equal(tool.name,"data_checksums",q);
  assert.deepEqual(tool.parameters.properties.from.enum,["utf8","hex","base64","base64url","base32","base32hex","base58","ascii85","base85","z85"]);
}
const samples=[["utf8",""],["utf8","123456789"],["utf8","測試🙂\nsecond line"],["hex","00 ff 80"],["base64","/wA="],["base64url","_wA"],["base32","mzXW6 YTBoi======"],["base32hex","cpnmuoj1e8======"],["ascii85","<~AoDTs@<)~>"],["base85","W^Zp|VR8"],["base58","2NEpo7TZRRrLZSi2U"],["z85","HelloWorld"]];
for(const n of [55,56,63,64,65,4097])samples.push(["utf8","x".repeat(n)]);
const vectors=samples.map(([from,text])=>{
  const bytes=from==="base58"?Buffer.from("Hello World!"):from==="z85"?Buffer.from("864FD26FB559F75B","hex"):(from.startsWith("base32") || from.endsWith("85")) ? Buffer.from("foobar") : Buffer.from(text.replace(from==="hex"?/ /g:/$/,""),from);
  const expected=crypto.createHash("sha256").update(bytes).digest("hex");
  const cli=run(["--checksums","--from",from,"--check",expected,"--json"],text);
  assert.equal(cli.sha256,expected);
  assert.equal(cli.bytes,bytes.length);
  assert.equal(cli.matches,true);
  const result=mcp("data_checksums",{text,from,expected:expected.toUpperCase()});
  assert.deepEqual(result.structuredContent,cli);
  return {from,text,...cli};
});
assert.equal(vectors[1].crc32,"cbf43926");
for(const [from,text] of [["base32","MZ======"],["base32hex","W0======"],["hex","f"],["base58","0OIl"],["ascii85","!z"],["base85","~~~~~"],["z85","abcd"],["z85","#####"],["base64","AB=="],["base64url","/w=="]]){
  assert.ok(mcp("data_checksums",{from,text,expected:""}).isError);
}
async function check(engine){
  const browser=await engine.launch(engine===webkit && process.env.WEBKIT_PATH ? {executablePath:process.env.WEBKIT_PATH} : {});
  try{
    for(const [locale,width,fallback] of [["zh-TW",720,false],["en",360,true],["ja",360,false],["ko",600,true]]){
      const page=await browser.newPage({locale,viewport:{width,height:560}});
      const errors=[];
      page.on("pageerror",e=>errors.push(e.message));
      await page.route("**/*",route=>{
        const js=route.request().url().endsWith("app.js");
        return route.fulfill({body:js?app.view.script:app.view.html,contentType:js?"text/javascript":"text/html; charset=utf-8"});
      });
      await page.addInitScript(fallback=>{
        if(fallback)Object.defineProperty(crypto,"subtle",{value:undefined});
        Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage(s){window.copied=s;return "OK";}}}}});
      },fallback);
      await page.goto("https://checksum.test/");
      assert.equal(await page.title(),app.name[locale]);
      for(const v of vectors){
        await page.selectOption("#format",v.from);
        await page.fill("#source",v.text);
        await page.fill("#expected",v.crc32.toUpperCase());
        await page.click("#run");
        await page.waitForFunction(()=>document.getElementById("status").dataset.state==="ok",null,{timeout:3000});
        assert.equal(await page.textContent("#sha256"),v.sha256);
        assert.equal(await page.textContent("#crc32"),v.crc32);
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      }
      await page.click("#copySha");
      assert.equal(await page.evaluate(()=>window.copied),"clip\n"+vectors.at(-1).sha256);
      await page.fill("#expected","00000000");
      assert.ok(await page.isEnabled("#copySha"));
      assert.equal(await page.getAttribute("#status","data-state"),"bad");
      await page.press("#source","Control+Enter");
      await page.waitForFunction(()=>document.getElementById("status").dataset.state==="bad");
      assert.equal(await page.textContent("#sha256"),vectors.at(-1).sha256);
      await page.selectOption("#format","base32");
      await page.fill("#source","MZ======");
      await page.click("#run");
      assert.equal(await page.textContent("#sha256"),"—");
      assert.ok((await page.textContent("#status")).length>0);
      await page.selectOption("#format","hex");
      await page.fill("#source","gg");
      await page.click("#run");
      assert.equal(await page.textContent("#sha256"),"—");
      assert.ok(await page.isDisabled("#copyCrc"));
      await page.click("#clear");
      assert.equal(await page.inputValue("#expected"),"");
      await page.selectOption("#format","file");
      assert.ok(await page.isHidden("#source"));
      await page.click("#run");
      assert.equal(await page.getAttribute("#status","data-state"),"bad");
      for(const n of [0,262144,1048632]){
        const buffer=Buffer.alloc(n,0xe3),name="測試 檔.bin";
        const sha=crypto.createHash("sha256").update(buffer).digest("hex");
        const crc=require("node:zlib").crc32(buffer).toString(16).padStart(8,"0");
        await page.setInputFiles("#file",{name,buffer,mimeType:"application/octet-stream"});
        assert.equal(await page.textContent("#fileName"),name);
        await page.fill("#expected",n===0?"SHA256 ("+name+") = "+sha:sha+"  "+name);
        await page.click("#run");
        await page.waitForFunction(()=>document.getElementById("status").dataset.state==="ok",null,{timeout:5000});
        assert.equal(await page.textContent("#sha256"),sha);
        assert.equal(await page.textContent("#crc32"),crc);
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      }
      const sha=await page.textContent("#sha256"),name="測試 檔.bin";
      const item=sha.toUpperCase()+" *images/"+name,other="0".repeat(64)+"  other.bin";
      await page.evaluate(()=>{
        window.reads=0;
        const slice=File.prototype.slice;
        File.prototype.slice=function(...args){window.reads++;return slice.apply(this,args);};
      });
      for(const [input,state] of [
        [other+"\r\n"+item+"\r\n","ok"],
        [other+"\nSHA256 ("+name+") = "+sha,"ok"],
        [item+"\n"+sha+"  "+name,"bad"],
        [item+"\nbroken","bad"],
        [other+"\n"+sha+"  absent","bad"],
        [other+"\n"+"0".repeat(64)+"  "+name,"bad"],
        [item,"ok"]
      ]){
        await page.fill("#expected",input);
        assert.equal(await page.getAttribute("#status","data-state"),state,input);
        assert.equal(await page.textContent("#sha256"),sha);
      }
      assert.equal(await page.evaluate(()=>window.reads),0);
      await page.evaluate(()=>{
        document.getElementById("form").requestSubmit();
        const box=document.getElementById("expected");
        box.value="00000000";
        box.dispatchEvent(new Event("input",{bubbles:true}));
      });
      await page.waitForFunction(()=>document.getElementById("status").dataset.state==="bad");
      assert.equal(await page.textContent("#sha256"),sha);
      assert.equal(await page.evaluate(()=>window.reads),5);
      await page.fill("#expected","0".repeat(64)+"  a\n"+"1".repeat(64)+"  b");
      await page.click("#run");
      assert.equal(await page.textContent("#sha256"),"—");
      await page.fill("#expected","");
      await page.evaluate(()=>{
        document.getElementById("form").requestSubmit();
        document.getElementById("cancel").click();
      });
      await page.waitForTimeout(100);
      assert.ok(await page.isHidden("#progress"));
      assert.ok(await page.isEnabled("#run"));
      assert.equal(await page.textContent("#sha256"),"—");
      await page.click("#clear");
      assert.ok(await page.isVisible("#source"));
      assert.deepEqual(errors,[]);
      await page.close();
      console.log(engine.name(),locale,fallback?"備援":"WebCrypto","通過");
    }
  }finally{await browser.close();}
}
(async()=>{for(const engine of [webkit,chromium])await check(engine);})().catch(e=>{console.error(e);process.exitCode=1;});
