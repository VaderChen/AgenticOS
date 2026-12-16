"use strict";
const assert=require("node:assert/strict");
const {execFileSync}=require("node:child_process");
const {chromium,webkit}=require("playwright");
const run=(args,input)=>execFileSync(process.argv[2],args,{input,encoding:"utf8",maxBuffer:33554432});
const {view}=JSON.parse(JSON.parse(run(["--bundled-apps-json"])).find(p=>p.id==="games.tide").package);
assert(view.html.includes('src="/app.js"'));
assert(run(["--find-tools","app:games.tide"]).includes("tide_drop"));
const empty="000000000";
const board=[...Array(12).fill(empty),"000011110","111100000","111111110"].join("/");
const args={board,placement:"1 1 9"};
const result=JSON.parse(run(["--local-tool","tide_drop",JSON.stringify(args)]));
assert.deepEqual(result,{waves:[1,1],row:13,board:[...Array(14).fill(empty),"000000001"].join("/")});
const rpc=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},
  {method:"notifications/initialized"},{method:"tools/call",id:2,params:{name:"tide_drop",arguments:args}}];
const out=run(["--mcp","--allow","tide_drop"],rpc.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n");
assert.deepEqual(JSON.parse(out.trim().split("\n").at(-1)).result.structuredContent,result);
const tool=(name,args)=>JSON.parse(run(["--local-tool",name,JSON.stringify(args)]));
const roof=board.replace(/^000000000/,"000000001");
const under={board:roof,placement:"1 1 9 2"};
assert.deepEqual(tool("tide_drop",under).waves,[1,1]);
for(const placement of ["1 1 9","1 1 9 0","1 1 9 16","1 1 9 14","1 1 9 2 3"]){
  assert.throws(()=>tool("tide_hint",{board:roof,placement}));
}
const hint=args=>{
  const msgs=rpc.slice(0,2).concat({method:"tools/call",id:2,params:{name:"tide_hint",arguments:args}});
  const reply=run(["--mcp","--allow","tide_hint"],msgs.map(m=>JSON.stringify({jsonrpc:"2.0",...m})).join("\n")+"\n");
  return JSON.parse(reply.trim().split("\n").at(-1)).result.structuredContent;
};
assert.deepEqual(hint(under).moves,["drop"]);
const low={board:[...Array(14).fill(empty),"111111000"].join("/"),placement:"1 0 4 2"};
assert.deepEqual(hint(low).moves,["right","right","right","drop"]);
// 牆另一側可消行，但同一高度無法穿過障礙。
const wall={board:[...Array(14).fill("000010000"),"111111000"].join("/"),placement:"1 0 1 2"};
assert.deepEqual(hint(wall).waves,[]);
(async()=>{
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch({executablePath:engine===webkit?process.env.GAMES_WEBKIT_BIN:process.env.GAMES_CHROMIUM_BIN});
    try{
      const page=await browser.newPage({locale:"zh-TW",viewport:{width:560,height:724}});
      const errors=[];
      page.on("pageerror",e=>errors.push(e.message));
      await page.setContent(view.html.replace('<script src="/app.js"></script>',""));
      // 固定盤面，保留實際鍵盤、計時器、繪圖和 Web Audio。
      await page.evaluate(()=>{
        window.notes=0;
        const proto=(window.AudioContext||window.webkitAudioContext).prototype;
        const create=proto.createOscillator;
        proto.createOscillator=function(){window.notes++;return create.call(this)};
      });
      await page.addScriptTag({content:view.script.replace("next=drawId();hud();paint();",`
        next=1;hud();paint();
        window.seedBoard=s=>{board=s.split("/").map(r=>Array.from(r,Number))};
        window.inspectGame=()=>({particles:particles.length,state,lines,score,board:board.map(r=>r.join("")).join("/")});
      `)});
      assert.deepEqual(errors,[]);
      const info=()=>page.evaluate(()=>inspectGame());
      await page.click("#go");
      await page.evaluate(s=>seedBoard(s),board);
      assert(await page.isHidden("#share"));
      await page.keyboard.press("ArrowDown");
      await page.keyboard.press("ArrowUp");
      await page.keyboard.press("p");
      await page.evaluate(()=>Object.defineProperty(navigator,"clipboard",{configurable:true,value:undefined}));
      await page.click("#share");
      assert(await page.isVisible("#snapshot"));
      const snapshot=JSON.parse(await page.inputValue("#snapshot"));
      assert.deepEqual(snapshot,{board,placement:"1 1 4 2"});
      assert(await page.locator("#snapshot").evaluate(el=>el.selectionEnd-el.selectionStart===el.value.length));
      await page.evaluate(()=>Object.defineProperty(navigator,"clipboard",{value:{writeText:async s=>{window.copied=s}}}));
      await page.click("#share");
      assert.deepEqual(JSON.parse(await page.evaluate(()=>window.copied)),snapshot);
      const advice=hint(snapshot);
      assert.deepEqual(advice.waves,[1,1]);
      assert.deepEqual(tool("tide_drop",{board,placement:advice.placement}),result);
      await page.keyboard.press("p");
      for(const action of advice.moves){
        await page.keyboard.press({left:"ArrowLeft",right:"ArrowRight",turn:"ArrowUp",drop:"Space"}[action]);
      }
      assert.equal((await info()).particles,63);
      await page.keyboard.press("p");
      assert.equal((await info()).state,"paused");
      assert(await page.isHidden("#share"));
      await page.keyboard.press("p");
      await page.waitForFunction(()=>inspectGame().lines===2&&!inspectGame().particles);
      const final=await info();
      assert.equal(final.board,result.board);
      assert.equal(final.score,323);
      assert(await page.evaluate(()=>notes>=14));
      await page.click("#sound");
      const before=await page.evaluate(()=>notes);
      await page.click("#turn");
      await page.click("#left");
      await page.click("#down");
      assert.equal(await page.evaluate(()=>notes),before);
      await page.evaluate(()=>window.dispatchEvent(new Event("blur")));
      assert.equal((await info()).state,"paused");
      for(const [width,height] of [[560,724],[340,570],[740,390]]){
        await page.setViewportSize({width,height});
        assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth&&document.documentElement.scrollHeight<=innerHeight));
        const box=await page.locator("#sea").boundingBox();
        assert(Math.abs(box.width/box.height-.6)<.01,JSON.stringify(box));
      }
      assert.deepEqual(errors,[]);
      console.log(engine.name(),"盤面複製、手動複製、MCP 可達落點、按鍵、按鈕、音效與靜音、連消粒子、暫停、版面及 MCP 試落一致");
    }finally{await browser.close()}
  }
})().catch(e=>{console.error(e);process.exitCode=1});
