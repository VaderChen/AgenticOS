"use strict";
const {spawnSync}=require("node:child_process");
const assert=require("node:assert/strict");
const binary=process.argv[2]||"target/debug/agenticos";
function call(args,input){
  const r=spawnSync(binary,args,{input,encoding:"utf8",maxBuffer:32*1024*1024});
  assert.equal(r.status,0,r.stderr);
  return r.stdout;
}
const id="utilities.image-size",name="image_size_calc";
const app=JSON.parse(JSON.parse(call(["--bundled-apps-json"])).find(a=>a.id===id).package);
assert.equal(app.category,"utilities");
for(const q of ["app:"+id,...Object.values(app.name),"等比例縮放","aspect ratio"]){
  const result=JSON.parse(call(["--find-tools",q,"--limit","1","--json"]));
  assert.equal(result.matches[0]?.tool.name,name,q);
}
const printName="image_print_size",printArgs={source:"3000x2000",paper:"297x210",ppi:"250"};
const printed=JSON.parse(call(["--image-size","print",printArgs.source,printArgs.paper,printArgs.ppi]));
assert.deepEqual(printed.required_px,{width:2924,height:2067});
assert.deepEqual(printed.print_mm,{width:304.8,height:203.2});
assert.deepEqual(printed.fit,{ppi:256,meets_target:true});
assert.deepEqual(printed.fill,{ppi:241,meets_target:false});
assert.deepEqual(JSON.parse(call(["--local-tool",printName,JSON.stringify(printArgs)])),printed);
for(const q of ["列印解析度","print resolution","印刷サイズ","인쇄 해상도"]){
  assert.equal(JSON.parse(call(["--find-tools",q,"--limit","1","--json"])).matches[0]?.tool.name,printName,q);
}
const cases=["top-left","top","top-right","left","center","right","bottom-left","bottom","bottom-right"].map((anchor,i)=>({
  source:i%2?"1001x670":"670x1001",target:"720x720",anchor
}));
cases.push({source:"4032x3024",target:"1920x1080",anchor:"center"},{source:"1x100000",target:"100000x1",anchor:"bottom-right"});
for(const item of cases){
  const {source,target,anchor}=item;
  item.result=JSON.parse(call(["--image-size",source,target,anchor]));
  assert.deepEqual(JSON.parse(call(["--local-tool",name,JSON.stringify({source,target,anchor})])),item.result);
}
for(const deferred of [false,true]){
  const requests=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"}];
  for(const [i,{source,target,anchor}] of [...cases,{source:"0x1",target:"1x1",anchor:"center"}].entries()){
    const params={name,arguments:{source,target,anchor}};
    requests.push({id:i+2,method:"tools/call",params:deferred?{name:"agenticos.call",arguments:params}:params});
  }
  const printCall={name:printName,arguments:printArgs};
  requests.push({id:100,method:"tools/call",params:deferred?{name:"agenticos.call",arguments:printCall}:printCall});
  const replies=call(["--mcp","--allow",name+","+printName,...(deferred?["--defer-tools"]:[])],
    requests.map(r=>JSON.stringify({jsonrpc:"2.0",...r})).join("\n")+"\n").trim().split("\n").map(JSON.parse);
  cases.forEach((item,i)=>assert.deepEqual(replies.find(r=>r.id===i+2).result.structuredContent,item.result));
  assert.ok(replies.at(-2).result.isError);
  assert.deepEqual(replies.at(-1).result.structuredContent,printed);
}
console.log("已核對工具搜尋、CLI、本機工具與兩種 MCP 呼叫。");
(async()=>{
  const {chromium,webkit}=require("playwright");
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch(engine===webkit && process.env.WEBKIT_PATH?{executablePath:process.env.WEBKIT_PATH}:{});
    try{
      for(const [locale,width] of [["zh-TW",760],["en",360],["ja",375],["ko",560]]){
        const page=await browser.newPage({locale,viewport:{width,height:600}});
        const errors=[];
        page.on("pageerror",e=>errors.push(e.message));
        await page.route("**/*",route=>{
          const js=route.request().url().endsWith("/app.js");
          return route.fulfill({body:js?app.view.script:app.view.html,contentType:js?"text/javascript; charset=utf-8":"text/html; charset=utf-8"});
        });
        await page.goto("https://size.test/");
        assert.equal(await page.title(),app.name[locale]);
        assert.equal(await page.locator("#fit b").innerText(),"1440 × 1080 px");
        if(width===760)assert.ok(await page.evaluate(()=>document.documentElement.scrollHeight<=innerHeight));
        if(process.env.IMAGE_SIZE_SAMPLE && locale==="zh-TW")await page.screenshot({path:process.env.IMAGE_SIZE_SAMPLE});
        for(const {source,target,anchor,result} of cases){
          const [w,h]=source.split("x"),[a,b]=target.split("x");
          await page.evaluate(values=>{
            document.querySelectorAll("#inputs article:not([hidden]) input").forEach((f,i)=>f.value=values[i]);
            document.querySelector("input").dispatchEvent(new Event("input"));
          },[w,h,a,b]);
          await page.selectOption("#anchor",anchor);
          for(const [selector,r] of [["#fit",result.fit_in_target],["#crop",result.crop_in_source]]){
            assert.equal(await page.locator(selector+" b").innerText(),r.width+" × "+r.height+" px");
            const detail=await page.locator(selector+" small").last().textContent();
            assert.deepEqual(detail.match(/\d+/g).map(Number),[r.x,r.y,r.right,r.bottom]);
          }
        }
        await page.fill("#sourceWidth","0");
        assert.ok(await page.locator("#results").isHidden());
        await page.click("#reset");
        await page.click("#swap");
        assert.equal(await page.inputValue("#sourceWidth"),"1920");
        await page.selectOption("#preset","1080x1920");
        assert.equal(await page.inputValue("#targetHeight"),"1920");
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        await page.click("#print");
        await page.selectOption("#format","210x297");
        await page.click("#inputs article:last-child button");
        await page.fill("#sourceWidth","3000");
        await page.fill("#sourceHeight","2000");
        await page.fill("#ppi","250");
        assert.deepEqual(await page.locator("#printResults b").allTextContents(),["304.8 × 203.2 mm","2924 × 2067 px"]);
        assert.match(await page.locator("#printResults small.low").innerText(),/241 PPI/);
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        await page.fill("#ppi","0");
        assert.ok(await page.locator("#printResults").isHidden());
        await page.click("#reset");
        assert.equal(await page.inputValue("#ppi"),"300");
        await page.click("#print");
        assert.ok(await page.locator("#results").isVisible());
        assert.deepEqual(errors,[]);
        await page.close();
      }
    }finally{await browser.close()}
    console.log(engine.name(),"四語版面與九種對齊通過。");
  }
})().catch(e=>{console.error(e);process.exitCode=1});
