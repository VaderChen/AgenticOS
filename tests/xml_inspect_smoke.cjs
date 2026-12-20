"use strict";
const assert=require("node:assert/strict");
const {execFileSync,spawnSync}=require("node:child_process");
const {chromium,webkit}=require("playwright");
const bin=process.argv[2],name="xml_inspect";
const run=(args,input)=>execFileSync(bin,args,{input,encoding:"utf8",maxBuffer:32*1024*1024});
const inspect=req=>JSON.parse(run(["--xml-inspect","-"],JSON.stringify(req)));
const xml='<list xmlns="urn:test" xmlns:p="urn:x" xmlns:b="urn:x"><p:item a="A"/>foo<b:item/>bar<p:item p:q="B &amp; C">前<![CDATA[<b>]]><!-- test --><i>中</i>後</p:item></list>';
const path="/list[1]/p:item[2]",req={xml,path};
const listing=inspect({xml}),answer=inspect(req);
assert.deepEqual(JSON.parse(run(["--xml-inspect","--raw"],xml)),listing);
assert.equal(listing.elements,5);assert.equal(listing.depth,3);assert.equal(listing.attributes,2);
assert.equal(answer.text,"前<b>中後");assert.equal(answer.namespace,"urn:x");
assert.deepEqual(answer.properties,[{name:"p:q",namespace:"urn:x",value:"B & C"}]);
assert.equal(inspect({xml,query:"b & c"}).items[0].path,path);
assert.equal(inspect({xml,query:"中"}).matches,1);
assert.equal(inspect({xml,query:"foobar"}).items[0].path,"/list[1]");
const tree=inspect({...req,format:"json"}).node;
const fragment=inspect({...req,format:"xml"}).xml;
assert.deepEqual(inspect({xml:fragment,format:"json"}).node,tree);
assert(fragment.includes("<!-- test -->"));
const shadow='<r xmlns:a="urn:original" xmlns="urn:x"><a:i xmlns:a="urn:override" xmlns=""><a:j/><x/></a:i></r>';
const nested=inspect({xml:shadow,path:"/r[1]/a:i[1]",format:"xml"}).xml;
assert.equal(nested,'<a:i xmlns:a="urn:override" xmlns=""><a:j/><x/></a:i>');
assert.equal(inspect({xml:nested,format:"json"}).node.children[1].namespace,null);
assert.deepEqual(tree.children,["前<b>",{name:"i",namespace:"urn:test",attributes:[],children:["中"]},"後"]);
const many="<r>"+"<i/>".repeat(300)+"</r>";
assert.equal(inspect({xml:many,limit:40}).next_offset,40);
assert.equal(inspect({xml:many,offset:300}).items[0].path,"/r[1]/i[300]");
const invalid=["<r></x>","<p:a/>","<r a='x' a='y'/>","<!DOCTYPE x SYSTEM 'https://example.org/a'><x/>","<r>&bad;</r>","<x/><y/>","<a>".repeat(49)+"</a>".repeat(49),"<r>"+"<i/>".repeat(2048)+"</r>"];
for(const data of [...invalid.map(xml=>({xml})),{xml,path:"/bad"},{xml,path,query:"foo"},{xml,offset:12},{xml,format:"bad"}]){
 assert.notEqual(spawnSync(bin,["--xml-inspect","-"],{input:JSON.stringify(data)}).status,0);
}
for(const q of ["XML 檢視器","XML Inspector","XML インスペクター","XML 검사기","app:development.xml-inspect"]){
 const result=JSON.parse(run(["--find-tools",q,"--json","--limit","1"]));
 assert.equal(result.matches[0]?.tool.name,name,q);
}
const args={request:JSON.stringify(req)};
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify(args)])),answer);
for(const mode of [["--allow",name],["--allow",name,"--defer-tools"],["--desktop-agent"]]){
 const params={name,arguments:args};
 const messages=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"},{method:"tools/call",id:2,params:mode.includes("--defer-tools")?{name:"agenticos.call",arguments:params}:params}];
 const reply=run(["--mcp",...mode],messages.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n");
 assert.deepEqual(JSON.parse(reply.trim().split("\n").pop()).result.structuredContent,answer);
}
console.log("XML 路徑、命名空間、混合內容、分頁、限制、探索及 MCP 通過");
if(process.env.CLI_ONLY)process.exit(0);
const {view}=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="development.xml-inspect").package);
(async()=>{for(const engine of [chromium,webkit]){
 const executablePath=engine===webkit?process.env.WEBKIT_PATH:process.env.CHROMIUM_PATH;
 const browser=await engine.launch({executablePath});
 try{for(const locale of ["zh-TW","en","ja","ko"]){
  const page=await browser.newPage({locale,viewport:{width:940,height:660}});
  const errors=[];page.on("pageerror",e=>errors.push(e.message));
  page.on("request",r=>errors.push(r.url()));page.setDefaultTimeout(3000);
  await page.setContent(view.html.replace('<script defer src="/app.js"></script>',""));
  await page.evaluate(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage(text){window.report=text;return "OK"}}}}}));
  await page.addScriptTag({content:require("node:fs").readFileSync("src/session/copy-only.js","utf8")+view.script});
  await page.click("#sample");
  await page.locator(".item").nth(4).click();
  assert.equal(await page.inputValue("#path"),"/catalog[1]/p:item[2]");
  assert(await page.evaluate(()=>document.documentElement.scrollHeight<=innerHeight));
  if(process.env.SHOT&&locale==="zh-TW"&&engine===chromium)await page.screenshot({path:process.env.SHOT});
  await page.fill("#source",shadow);
  await page.locator(".item").nth(1).click();await page.selectOption("#mode","xml");
  const copy=await page.inputValue("#result");
  assert.deepEqual(inspect({xml:copy,format:"json"}).node,inspect({xml:nested,format:"json"}).node);
  await page.fill("#source",xml);
  assert.deepEqual(await page.locator(".item").evaluateAll(els=>els.map(e=>e.title)),listing.items.map(n=>n.path));
  await page.click("#collapse");assert.equal(await page.locator(".item").count(),1);
  await page.click("#expand");await page.keyboard.press("Control+f");
  assert(await page.evaluate(()=>document.activeElement.id==="query"));
  await page.fill("#query","b & c");assert.equal(await page.inputValue("#path"),path);
  await page.click("#copyPath");assert.equal(await page.evaluate(()=>window.report),"clip\n"+path);
  await page.selectOption("#mode","text");assert.equal(await page.inputValue("#result"),answer.text);
  await page.selectOption("#mode","xml");
  assert.deepEqual(inspect({xml:await page.inputValue("#result"),format:"json"}).node,tree);
  await page.selectOption("#mode","json");assert.deepEqual(JSON.parse(await page.inputValue("#result")),tree);
  await page.click("#copy");assert.deepEqual(JSON.parse((await page.evaluate(()=>window.report)).slice(5)),tree);
  await page.setViewportSize({width:340,height:660});
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  if(locale==="en"){
   for(const bad of invalid){
    await page.fill("#source",bad);
    assert.equal(await page.getAttribute("#source","aria-invalid"),"true",engine.name()+" "+bad.slice(0,60));
    assert.equal(await page.inputValue("#result"),"");
   }
   await page.fill("#source","<root><![CDATA[<!DOCTYPE r>]]></root>");
   assert.equal(await page.getAttribute("#source","aria-invalid"),null);
   await page.fill("#source",'<root><script>window.executed=true</script><img src="https://example.org/a"/></root>');
   assert.equal(await page.evaluate(()=>!!window.executed),false);
   await page.fill("#source","<root>"+"a".repeat(17000)+"</root>");await page.selectOption("#mode","text");
   await page.click("#copy");
   assert.equal(await page.evaluate(()=>document.getElementById("result").selectionEnd),17000);
   await page.fill("#source",many);await page.click("#more");await page.click("#more");
   assert.equal(await page.locator(".item").count(),301);
  }
  await page.click("#clear");assert(await page.isDisabled("#copy"));assert.deepEqual(errors,[]);
  await page.close();
 }console.log(engine.name(),"四語系、樹狀導覽、複製、錯誤處理與窄視窗通過")}
 finally{await browser.close()}
}})().catch(e=>{console.error(e);process.exitCode=1});
