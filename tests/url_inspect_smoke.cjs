"use strict";
const assert=require("node:assert/strict");
const {execFileSync,spawnSync}=require("node:child_process");
const {chromium,webkit}=require("playwright");
const bin=process.argv[2],name="url_inspect";
const run=(args,input)=>execFileSync(bin,args,{input,encoding:"utf8",maxBuffer:32*1024*1024});
const {view}=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(a=>a.id==="development.url-inspect").package);
const url="https://example.org/書?q=a+b&tag=1&tag=%2f%2B&%75tm_Source=mail&FBCLID=x&flag#章?1";
const req={url,remove:[2],remove_tracking:true};
const inspect=o=>JSON.parse(run(["--url-inspect","-"],JSON.stringify(o)));
const result=inspect(req);
assert.equal(result.output,"https://example.org/書?q=a+b&tag=%2f%2B&flag#章?1");
assert.equal(result.parameters[0].value,"a b");
assert.equal(result.parameters[2].value,"/+");
assert.equal(inspect({url}).output,url);
assert.equal(inspect({url:"https://example.org/?utm_medium=mail#x",remove_tracking:true}).output,"https://example.org/#x");
assert.equal(inspect({url:"https://example.org/?x&&a=1&",remove:[3]}).output,"https://example.org/?x&&");
const edited={url,replace:[{index:3,value:"新 +&=#/%"}],remove_fragment:true,remove_tracking:true};
const changed=inspect(edited);
assert.equal(changed.output,"https://example.org/書?q=a+b&tag=1&tag=%E6%96%B0+%2B%26%3D%23%2F%25&flag");
assert.equal(inspect({url,replace:[{index:3,value:"/+"}]}).output,url);
const base="https://example.org/docs/guide/index.html?tag=a+b&tag=%2f&utm_source=mail#old";
const relative={base,url:"../api?q=書&tag=%2b&tag=2&utm_source=mail#新",remove_tracking:true,replace:[{index:3,value:"x+y"}]};
const resolved=inspect(relative);
assert.equal(resolved.output,"https://example.org/docs/api?q=書&tag=%2b&tag=x%2By#新");
const examples=[
 ["#新",base.split("#")[0]+"#新"],
 ["?q=%2B&flag#章?1","https://example.org/docs/guide/index.html?q=%2B&flag#章?1"],
 ["../../圖","https://example.org/%E5%9C%96"],
 ["/a?","https://example.org/a?"],
 ["//cdn.example.org/a#","https://cdn.example.org/a#"],
 [url,url],
];
for(const [ref,expected] of examples)assert.equal(inspect({url:ref,base}).output,expected);
const invalidRefs=["///example.org","//user:p@example.org/","file:///abc","http:missing","a b","a\\b","?x="+"a".repeat(4080)];
for(const bad of [{url:"../a"},{url:"/a",base:"http://a:b@example.org/"},{url:"/a",base:"file:///a"},...invalidRefs.map(url=>({base,url})),{...edited,remove:[3]},{...edited,replace:edited.replace.concat(edited.replace)},{url,replace:[{index:1,value:"書".repeat(500)}]},{url:"file:///a"},{url:"http://u:p@a/"},{url:"https:///a"},{url:"https://a/?"+'x&'.repeat(128)},{url,remove:[0]},{url,remove:[7]}]){
 assert.notEqual(spawnSync(bin,["--url-inspect",JSON.stringify(bad)]).status,0);
}
const append=[{key:"tag",value:"新 +&"},{key:"a=b #",value:""},{key:"UTM_new",value:"test"}];
const extended={...relative,append};
const appended=inspect(extended);
assert.equal(appended.output,resolved.output.replace("#新","&tag=%E6%96%B0+%2B%26&a%3Db+%23=#新"));
assert.deepEqual(appended.parameters,resolved.parameters);
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify({request:JSON.stringify(extended)})])),appended);
const single=[{key:"a",value:"2"}];
for(const v of ["https://a/","https://a/?","https://a/?x=1"]){
 assert.equal(inspect({url:v+"#end",append:single,remove:v.endsWith("1")?[1]:[]}).output,"https://a/?a=2#end");
}
const full="https://a/?"+Array(128).fill("tag").join("&");
assert.equal(inspect({url:full,remove:[1],append:single}).output,full.slice(0,-3)+"a=2");
for(const bad of [{url:full,append:single},{url,append:[{key:"",value:"x"}]},{url,append:[{key:"a"}]},
 {url,append:[{key:"x",value:"書".repeat(500)}]},{url,append:Array(129).fill(single[0])}]){
 assert.notEqual(spawnSync(bin,["--url-inspect",JSON.stringify(bad)]).status,0);
}
const args={request:JSON.stringify(req)};
assert.deepEqual(JSON.parse(run(["--local-tool",name,JSON.stringify(args)])),result);
for(const q of ["新增網址參數","add URL parameters","クエリパラメータを追加","쿼리 매개변수 추가","app:網址檢視器","url inspector","網址檢視器","相對網址","resolve relative URL","相対URL","상대 URL"]){
 assert.equal(JSON.parse(run(["--find-tools",q,"--json","--limit","1"])).matches[0].tool.name,name);
}
for(const [payload,expected] of [[{request:JSON.stringify(extended)},appended],[args,result],[{request:JSON.stringify(relative)},resolved],[{request:JSON.stringify(edited)},changed]])
for(const mode of [["--allow",name],["--allow",name,"--defer-tools"],["--desktop-agent"]]){
 const params={name,arguments:payload};
 const messages=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"},{method:"tools/call",id:2,params:mode.includes("--defer-tools")?{name:"agenticos.call",arguments:params}:params}];
 const reply=run(["--mcp",...mode],messages.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n");
 assert.deepEqual(JSON.parse(reply.trim().split("\n").pop()).result.structuredContent,expected);
}
(async()=>{for(const engine of [chromium,webkit]){
 const b=await engine.launch(engine===webkit&&process.env.WEBKIT_BIN?{executablePath:process.env.WEBKIT_BIN}:{});
 try{for(const locale of ["zh-TW","en","ja","ko"]){
  const page=await b.newPage({locale,viewport:{width:840,height:620}});
  page.setDefaultTimeout(3000);
  const errors=[];page.on("pageerror",e=>errors.push(e.message));
  await page.setContent(view.html.replace('<script defer src="/app.js"></script>',""));
  await page.addScriptTag({content:view.script});
  await page.evaluate(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage(text){window.report=text;return "OK"}}}}}));
  await page.fill("#source",url);
  assert.equal(await page.inputValue("#output"),url);
  await page.locator("#rows textarea").nth(2).fill(edited.replace[0].value);
  await page.uncheck("#keepFragment");
  await page.click("#clean");
  assert.equal(await page.inputValue("#output"),changed.output);
  await page.click("#restore");
  assert.equal(await page.inputValue("#output"),url);
  await page.locator("#rows input").nth(1).uncheck();
  await page.click("#clean");
  await page.click("#copy");
  assert.equal(await page.evaluate(()=>window.report),"clip\n"+result.output);
  assert(await page.evaluate(()=>document.documentElement.scrollHeight<=innerHeight));
  if(process.env.SHOT&&locale==="zh-TW"&&engine===chromium)await page.screenshot({path:process.env.SHOT});
  await page.setViewportSize({width:340,height:650});
  await page.click("#restore");
  assert.equal(await page.inputValue("#output"),url);
  for(const v of ["https://例子.測試/?a=1&gclid=1#片段","https://a/?x&&a=1&","https://a/?%3Cimg%3E="+"x".repeat(450)]){
   await page.fill("#source",v);
   assert.equal(await page.inputValue("#output"),v);
   assert.equal(await page.locator("img").count(),0);
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  }
  await page.click("#toggleBase");
  await page.fill("#base",base);
  for(const [ref,expected] of examples){
   await page.fill("#source",ref);
   assert.equal(await page.inputValue("#output"),expected);
  }
  for(const ref of invalidRefs){
   await page.fill("#source",ref);
   assert(await page.isDisabled("#copy"),ref);
   assert.equal(await page.inputValue("#output"),"");
  }
  await page.fill("#source",relative.url);
  await page.locator("#rows textarea").nth(2).fill("x+y");
  await page.click("#clean");
  assert.equal(await page.inputValue("#output"),resolved.output);
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  for(const {key,value} of append){
   await page.click("#add");
   assert(await page.isDisabled("#copy"));
   const fields=page.locator(".extra").last().locator("textarea");
   await fields.first().fill(key);
   await fields.last().fill(value);
  }
  await page.click("#clean");
  assert.equal(await page.inputValue("#output"),appended.output);
  assert.equal(await page.locator(".extra").count(),2);
  assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await page.locator(".extra button").first().click();
  assert.equal(await page.inputValue("#output"),appended.output.replace("&tag=%E6%96%B0+%2B%26",""));
  await page.click("#restore");
  assert.equal(await page.locator(".extra").count(),0);
  assert.equal(await page.inputValue("#output"),inspect({base,url:relative.url}).output);
  await page.fill("#source","/path#end");
  await page.click("#add");
  await page.locator(".extra textarea").first().fill("tag");
  await page.locator(".extra textarea").last().fill("a+b");
  assert.equal(await page.inputValue("#output"),"https://example.org/path?tag=a%2Bb#end");
  await page.fill("#source",full);
  assert(await page.isDisabled("#add"));
  await page.locator("#rows input").first().uncheck();
  assert(await page.isEnabled("#add"));
  await page.fill("#source",relative.url);
  if(process.env.BASE_SHOT&&locale==="zh-TW"&&engine===chromium){
   await page.setViewportSize({width:840,height:680});
   await page.screenshot({path:process.env.BASE_SHOT,fullPage:true});
  }
  await page.click("#toggleBase");
  assert(await page.isDisabled("#copy"));
  await page.click("#toggleBase");
  await page.fill("#base","http://u:p@example.org/");
  assert(await page.isDisabled("#copy"));
  await page.fill("#base",base);
  await page.fill("#source","http://u:p@example.org/");
  assert(await page.isDisabled("#copy"));
  await page.click("#sample");
  assert(await page.isEnabled("#clean"));
  await page.click("#clear");
  assert.equal(await page.inputValue("#output"),"");
  assert.deepEqual(errors,[]);await page.close();
  console.log(engine.name(),locale,"通過");
 }}finally{await b.close()}
}})().catch(e=>{console.error(e);process.exitCode=1});
