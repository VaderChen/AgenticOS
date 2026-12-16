"use strict";
const {spawnSync}=require("node:child_process");
const assert=require("node:assert/strict");
const {webkit,chromium}=require("playwright");
const binary=process.argv[2]||"target/debug/agenticos";
function call(args,input){
  const r=spawnSync(binary,args,{encoding:"utf8",input,maxBuffer:16*1024*1024});
  assert.equal(r.status,0,r.stderr);
  return r.stdout;
}
const id="development.color-contrast",name="color_contrast";
const app=JSON.parse(JSON.parse(call(["--bundled-apps-json"])).find(a=>a.id===id).package);
assert.equal(app.category,"development");
for(const q of ["app:"+id,"色彩對比","color contrast","色のコントラスト","색상 대비"]){
  const tool=JSON.parse(call(["--find-tools",q,"--limit","1","--json"])).matches[0].tool;
  assert.equal(tool.name,name);
}
const vectors=[["#000","fff"],["#77767c","FFFFFF"],["#abc","AABBCC"],["f00","fff"],["#00f","#fff"],["777","777"],["fff","fff"],["000","000"],[" #0f0 ","#111"]];
const results=vectors.map(([a,b])=>JSON.parse(call(["--color-contrast",a,b])));
assert.equal(results[0].ratio,21);
assert.ok(results[1].ratio<4.5 && results[1].ratio>4.499 && !results[1].normal.aa);
assert.equal(results[2].ratio,1);
assert.ok(Math.abs(results[3].ratio-3.99847677)<1e-7);
for(const deferred of [false,true]){
  const requests=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"}];
  for(const [i,[foreground,background]] of [...vectors,["#FFF0","fff"]].entries()){
    const params={name,arguments:{foreground,background}};
    requests.push({id:i+2,method:"tools/call",params:deferred?{name:"agenticos.call",arguments:params}:params});
  }
  const replies=call(["--mcp","--allow",name,...(deferred?["--defer-tools"]:[])],
    requests.map(r=>JSON.stringify({jsonrpc:"2.0",...r})).join("\n")+"\n").trim().split("\n").map(JSON.parse);
  results.forEach((r,i)=>assert.deepEqual(replies[i+1].result.structuredContent,r));
  assert.ok(replies.at(-1).result.isError);
}
(async()=>{
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch();
    try{
      for(const [locale,width] of [["zh-TW",720],["en",360],["ja",375],["ko",540]]){
        const page=await browser.newPage({locale,viewport:{width,height:540}});
        const errors=[];
        page.on("pageerror",e=>errors.push(e.message));
        await page.route("**/*",route=>{
          const js=route.request().url().endsWith("/app.js");
          return route.fulfill({body:js?app.view.script:app.view.html,contentType:js?"text/javascript; charset=utf-8":"text/html; charset=utf-8"});
        });
        await page.addInitScript(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{
          postMessage(s){window.copied=s;return "OK";}
        }}}}));
        await page.goto("https://contrast.test/");
        assert.equal(await page.title(),app.name[locale]);
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        for(const [i,[fg,bg]] of vectors.entries()){
          await page.fill("#foreground",fg);await page.fill("#background",bg);
          const r=results[i];
          const fixes=page.locator("#fixes button:not(#undo)");
          const options=r.suggestions.filter(s=>s.foreground);
          assert.deepEqual(await fixes.allTextContents(),options.map(s=>s.target+":1 · "+s.foreground));
          assert.equal(await page.locator("#fixes span").count(),r.suggestions.length-options.length);
          assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
          if(options.length){
            const choice=options.at(-1);
            await fixes.last().click();
            assert.equal(await page.inputValue("#foreground"),choice.foreground);
            assert.equal(await page.inputValue("#background"),bg);
            assert.equal(await page.textContent("#ratio"),Math.floor(choice.ratio*1000)/1000+" : 1");
            await page.click("#copy");
            assert.equal(await page.evaluate(()=>window.copied),"clip\ncolor: "+choice.foreground+"; background-color: "+r.background.hex+";");
            await page.click("#undo");
            assert.equal(await page.inputValue("#foreground"),fg);
          }
          assert.equal(await page.inputValue("#css"),r.css);
          assert.equal(await page.textContent("#ratio"),Math.floor(r.ratio*1000)/1000+" : 1");
          assert.deepEqual(await page.locator("td").evaluateAll(cells=>cells.map(c=>c.dataset.pass==="true")),
            [r.normal.aa,r.normal.aaa,r.large.aa,r.large.aaa]);
        }
        await page.click("#copy");
        assert.equal(await page.evaluate(()=>window.copied),"clip\n"+results.at(-1).css);
        await page.click("#swap");
        assert.equal(await page.inputValue("#foreground"),"#111");
        await page.locator("input[type=range]").first().press("End");
        assert.equal(await page.inputValue("#foreground"),"#FF1111");
        await page.fill("#foreground","1234");
        assert.equal(await page.inputValue("#css"),"");
        assert.ok(await page.isDisabled("#copy"));
        assert.equal(await page.textContent("#fixes"),"");
        await page.click("#reset");
        assert.equal(await page.inputValue("#foreground"),"#1556A5");
        assert.deepEqual(errors,[]);
        if(process.env.SCREEN_DIR && locale==="zh-TW")await page.screenshot({path:process.env.SCREEN_DIR+"/"+engine.name()+".png"});
        await page.close();
      }
      console.log(engine.name(),"四語色彩對比、門檻精度、滑桿、複製、錯誤清除、CLI 與 MCP 通過");
    }finally{await browser.close();}
  }
})().catch(e=>{console.error(e);process.exitCode=1;});
